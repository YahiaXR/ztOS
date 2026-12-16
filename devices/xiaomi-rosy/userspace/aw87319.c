// SPDX-License-Identifier: GPL-2.0-or-later
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define AW87319_ADDR     0x58
#define AW87319_CHIPID   0x9B
#define AW87319_I2C_DEV  "7af8000.i2c"
#define AW87319_PIDFILE  "/run/aw87319.pid"
#define GPIOSET_BIN      "/usr/bin/gpioset"

static int find_i2c_bus(void) {
    DIR *dir = opendir("/sys/class/i2c-dev");
    if (!dir)
        return -1;

    struct dirent *ent;
    int bus = -1;
    while ((ent = readdir(dir)) != NULL) {
        if (strncmp(ent->d_name, "i2c-", 4) != 0)
            continue;
        char devlink[512];
        char resolved[512];
        snprintf(devlink, sizeof(devlink), "/sys/class/i2c-dev/%s/device", ent->d_name);
        if (realpath(devlink, resolved) && strstr(resolved, AW87319_I2C_DEV) != NULL) {
            bus = atoi(ent->d_name + 4);
            break;
        }
    }
    closedir(dir);
    return bus;
}

static int open_i2c(int *out_bus) {
    int bus = find_i2c_bus();
    if (bus < 0) {
        fprintf(stderr, "aw87319: i2c adapter %s not found\n", AW87319_I2C_DEV);
        return -1;
    }
    char path[64];
    snprintf(path, sizeof(path), "/dev/i2c-%d", bus);
    int fd = open(path, O_RDWR);
    if (fd < 0) {
        fprintf(stderr, "aw87319: open(%s): %s\n", path, strerror(errno));
        return -1;
    }
    if (ioctl(fd, I2C_SLAVE_FORCE, AW87319_ADDR) < 0) {
        fprintf(stderr, "aw87319: ioctl(I2C_SLAVE_FORCE, 0x%02x): %s\n",
                AW87319_ADDR, strerror(errno));
        close(fd);
        return -1;
    }
    if (out_bus)
        *out_bus = bus;
    return fd;
}

static int i2c_write_reg(int fd, uint8_t reg, uint8_t val) {
    union i2c_smbus_data data;
    data.byte = val;
    struct i2c_smbus_ioctl_data args = {
        .read_write = I2C_SMBUS_WRITE,
        .command = reg,
        .size = I2C_SMBUS_BYTE_DATA,
        .data = &data,
    };
    if (ioctl(fd, I2C_SMBUS, &args) < 0) {
        fprintf(stderr, "aw87319: write reg 0x%02x=0x%02x failed: %s\n",
                reg, val, strerror(errno));
        return -1;
    }
    return 0;
}

static int i2c_read_reg(int fd, uint8_t reg, uint8_t *val) {
    union i2c_smbus_data data;
    struct i2c_smbus_ioctl_data args = {
        .read_write = I2C_SMBUS_READ,
        .command = reg,
        .size = I2C_SMBUS_BYTE_DATA,
        .data = &data,
    };
    if (ioctl(fd, I2C_SMBUS, &args) < 0) {
        fprintf(stderr, "aw87319: read reg 0x%02x failed: %s\n", reg, strerror(errno));
        return -1;
    }
    *val = data.byte;
    return 0;
}

static pid_t read_gpioset_pid(void) {
    FILE *f = fopen(AW87319_PIDFILE, "r");
    if (!f)
        return -1;
    long pid = -1;
    if (fscanf(f, "%ld", &pid) != 1 || pid <= 1) {
        fclose(f);
        return -1;
    }
    fclose(f);

    if (kill((pid_t)pid, 0) != 0 && errno != EPERM)
        return -1;

    char comm_path[64];
    char comm[64] = {0};
    snprintf(comm_path, sizeof(comm_path), "/proc/%ld/comm", pid);
    FILE *cf = fopen(comm_path, "r");
    if (!cf)
        return -1;
    if (fgets(comm, sizeof(comm), cf) == NULL) {
        fclose(cf);
        return -1;
    }
    fclose(cf);
    if (strncmp(comm, "gpioset", 7) != 0)
        return -1;
    return (pid_t)pid;
}

static int ensure_gpio_high(int fd, int *started_now) {
    if (started_now)
        *started_now = 0;

    if (read_gpioset_pid() > 0)
        return 0;

    pid_t pid = fork();
    if (pid < 0) {
        fprintf(stderr, "aw87319: fork failed: %s\n", strerror(errno));
        return -1;
    }
    if (pid == 0) {
        setsid();
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            if (devnull > STDERR_FILENO)
                close(devnull);
        }
        execl(GPIOSET_BIN, "gpioset", "-c", "gpiochip0", "96=1", (char *)NULL);
        _exit(127);
    }

    FILE *pf = fopen(AW87319_PIDFILE, "w");
    if (pf) {
        fprintf(pf, "%ld\n", (long)pid);
        fclose(pf);
    }
    usleep(20000);
    if (i2c_write_reg(fd, 0x64, 0x2C) < 0)
        return -1;
    if (started_now)
        *started_now = 1;
    return 0;
}

static int verify_chipid(int fd) {
    uint8_t id = 0;
    for (int i = 0; i < 3; i++) {
        if (i2c_read_reg(fd, 0x00, &id) == 0 && id == AW87319_CHIPID)
            return 0;
        usleep(2000);
    }
    fprintf(stderr, "aw87319: unexpected CHIPID 0x%02x (expected 0x%02x)\n",
            id, AW87319_CHIPID);
    return -1;
}

static int cmd_init(int fd) {
    int started = 0;
    if (ensure_gpio_high(fd, &started) < 0)
        return 1;
    if (!started && i2c_write_reg(fd, 0x64, 0x2C) < 0)
        return 1;
    if (verify_chipid(fd) < 0)
        return 1;
    return i2c_write_reg(fd, 0x01, 0x00) < 0 ? 1 : 0;
}

static int cmd_on(int fd) {
    if (ensure_gpio_high(fd, NULL) < 0)
        return 1;
    /* Unlock and bring up bias/charge-pump before writing AGC/mode registers,
       since AW87319 ignores 0x02/0x06/0x08/0x09 writes while 0x01==0x00. */
    if (i2c_write_reg(fd, 0x64, 0x2C) < 0)
        return 1;
    if (i2c_write_reg(fd, 0x01, 0x03) < 0)
        return 1;
    usleep(3000);
    /* Exact Android CONFIG_D1_ROSY speaker register values (aw87319.c) */
    static const uint8_t seq[][2] = {
        { 0x02, 0x28 },
        { 0x03, 0x05 },
        { 0x04, 0x04 },
        { 0x05, 0x0D },
        { 0x06, 0x05 },
        { 0x07, 0x52 },
        { 0x08, 0x28 },
        { 0x09, 0x02 },
        { 0x01, 0x07 },
    };
    for (size_t i = 0; i < sizeof(seq) / sizeof(seq[0]); i++) {
        if (i2c_write_reg(fd, seq[i][0], seq[i][1]) < 0)
            return 1;
    }
    return 0;
}

static int cmd_off(int fd) {
    return i2c_write_reg(fd, 0x01, 0x00) < 0 ? 1 : 0;
}

static int cmd_stop(int fd) {
    int rc = i2c_write_reg(fd, 0x01, 0x00);
    pid_t pid = read_gpioset_pid();
    if (pid > 0)
        kill(pid, SIGTERM);
    unlink(AW87319_PIDFILE);
    return rc < 0 ? 1 : 0;
}

static int cmd_status(int fd, int bus) {
    pid_t pid = read_gpioset_pid();
    printf("bus=i2c-%d addr=0x%02x gpioset_pid=%ld\n", bus, AW87319_ADDR, (long)pid);
    printf("regs[0x00..0x09]:");
    for (uint8_t r = 0x00; r <= 0x09; r++) {
        uint8_t v = 0;
        if (i2c_read_reg(fd, r, &v) < 0)
            return 1;
        printf(" %02x", v);
    }
    printf("\n");
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "Usage: %s {init|on|off|stop|status}\n", argv[0]);
        return 1;
    }

    int bus = -1;
    int fd = open_i2c(&bus);
    if (fd < 0)
        return 1;

    int rc = 1;
    if (strcmp(argv[1], "init") == 0)
        rc = cmd_init(fd);
    else if (strcmp(argv[1], "on") == 0)
        rc = cmd_on(fd);
    else if (strcmp(argv[1], "off") == 0)
        rc = cmd_off(fd);
    else if (strcmp(argv[1], "stop") == 0)
        rc = cmd_stop(fd);
    else if (strcmp(argv[1], "status") == 0)
        rc = cmd_status(fd, bus);
    else
        fprintf(stderr, "Usage: %s {init|on|off|stop|status}\n", argv[0]);

    close(fd);
    return rc;
}
