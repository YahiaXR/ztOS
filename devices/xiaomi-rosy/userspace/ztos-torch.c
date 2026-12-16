// SPDX-License-Identifier: GPL-2.0-or-later
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>

static volatile uint32_t *ch7;

static int spmi_write8(uint8_t reg, uint8_t val) {
    ch7[0x10 / 4] = val;
    ch7[0x00 / 4] = ((uint32_t)reg << 4);
    for (int i = 0; i < 10000; i++) {
        uint32_t st = ch7[0x08 / 4];
        if (st & 1) return (st & ~1) ? -1 : 0;
    }
    return -1;
}

int main(int argc, char **argv) {
    int level = 0;
    if (argc > 1) {
        if (strcmp(argv[1], "on") == 0)
            level = 9;
        else if (strcmp(argv[1], "off") == 0)
            level = 0;
        else
            level = atoi(argv[1]);
    }
    if (level < 0) level = 0;
    if (level > 15) level = 15;

    int fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0) {
        perror("open /dev/mem");
        return 1;
    }
    /* SPMI channel 7 on msm8953/pmi8950 = USID 3, peripheral 0xd3 (Flash LED) */
    ch7 = mmap(NULL, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0x02400000 + 7 * 0x8000);
    if (ch7 == MAP_FAILED) {
        perror("mmap spmi ch7");
        close(fd);
        return 1;
    }

    if (level > 0) {
        spmi_write8(0xd0, 0xa5);
        spmi_write8(0xe4, 0x00); /* Torch mode enable (continuous) */
        spmi_write8(0xd0, 0xa5);
        spmi_write8(0x40, 0x00); /* Disable safety timer while in torch mode */
        spmi_write8(0x41, 0x0f); /* Max current = torch clamp (200 mA) */
        spmi_write8(0x42, (uint8_t)level); /* LED1 (rear flash) current */
        spmi_write8(0x43, 0x00);           /* LED2 (front flash) off */
        spmi_write8(0x4f, 0x80); /* SW VREG_OK force */
        spmi_write8(0x46, 0xc0); /* Enable module + LED1 only */
        spmi_write8(0x47, 0x80); /* SW strobe LED1 only */
    } else {
        spmi_write8(0x47, 0x00);
        spmi_write8(0x46, 0x60);
        spmi_write8(0x4f, 0x40);
        spmi_write8(0x42, 0x00);
        spmi_write8(0x43, 0x00);
        spmi_write8(0xd0, 0xa5);
        spmi_write8(0x40, 0x13);
        spmi_write8(0xd0, 0xa5);
        spmi_write8(0xe4, 0x03);
    }

    munmap((void *)ch7, 0x1000);
    close(fd);

    mkdir("/run/ztos-torch", 0755);
    FILE *f = fopen("/run/ztos-torch/brightness", "w");
    if (f) {
        fprintf(f, "%d\n", level);
        fclose(f);
        chmod("/run/ztos-torch/brightness", 0666);
    }
    return 0;
}
