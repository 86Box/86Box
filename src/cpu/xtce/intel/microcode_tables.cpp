// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Andrew Jenner
// Copyright (C) 2026 Daniel Balsom

// Generated from Intel microcode. Do not edit.
#include "GeneratedCpu.h"
using GeneratedCpu = marty::intel::GeneratedCpu;

const uint8_t GeneratedCpu::mc_columns[2048] = {
    0x02,0x04,0xff,0xff,0x02,0x04,0xff,0xff,0x02,0x04,0xff,0xff,0x02,0x04,0xff,0xff, // 000-00f
    0x06,0xff,0xff,0xff,0x06,0xff,0xff,0xff,0x0b,0xff,0xff,0xff,0x0e,0xff,0xff,0xff, // 010-01f
    0x02,0xff,0xff,0xff,0x02,0xff,0xff,0xff,0x02,0xff,0xff,0xff,0x02,0xff,0xff,0xff, // 020-02f
    0x06,0xff,0xff,0xff,0x06,0xff,0xff,0xff,0x0b,0xff,0xff,0xff,0x0e,0xff,0xff,0xff, // 030-03f
    0x02,0xff,0xff,0xff,0x02,0xff,0xff,0xff,0x02,0xff,0xff,0xff,0x02,0xff,0xff,0xff, // 040-04f
    0x06,0xff,0xff,0xff,0x06,0xff,0xff,0xff,0x0b,0xff,0xff,0xff,0x0e,0xff,0xff,0xff, // 050-05f
    0x02,0xff,0xff,0xff,0x02,0xff,0xff,0xff,0x02,0xff,0xff,0xff,0x02,0xff,0xff,0xff, // 060-06f
    0x06,0xff,0xff,0xff,0x06,0xff,0xff,0xff,0x0b,0xff,0xff,0xff,0x0e,0xff,0xff,0xff, // 070-07f
    0x02,0xff,0xff,0xff,0x02,0xff,0xff,0xff,0x02,0xff,0xff,0xff,0x02,0xff,0xff,0xff, // 080-08f
    0x06,0xff,0xff,0xff,0x06,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0x51,0xff,0xff,0xff, // 090-09f
    0x02,0xff,0xff,0xff,0x02,0xff,0xff,0xff,0x02,0xff,0xff,0xff,0x02,0xff,0xff,0xff, // 0a0-0af
    0x06,0xff,0xff,0xff,0x06,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0x51,0xff,0xff,0xff, // 0b0-0bf
    0x02,0xff,0xff,0xff,0x02,0xff,0xff,0xff,0x02,0xff,0xff,0xff,0x02,0xff,0xff,0xff, // 0c0-0cf
    0x06,0xff,0xff,0xff,0x06,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0x52,0x53,0xff,0xff, // 0d0-0df
    0x02,0xff,0xff,0xff,0x02,0xff,0xff,0xff,0x02,0xff,0xff,0xff,0x02,0xff,0xff,0xff, // 0e0-0ef
    0x06,0xff,0xff,0xff,0x06,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0x52,0x53,0xff,0xff, // 0f0-0ff
    0x5f,0x60,0x61,0xff,0x5f,0x60,0x61,0xff,0x5f,0x60,0x61,0xff,0x5f,0x60,0x61,0xff, // 100-10f
    0x5f,0x60,0x61,0xff,0x5f,0x60,0x61,0xff,0x5f,0x60,0x61,0xff,0x5f,0x60,0x61,0xff, // 110-11f
    0x5f,0x60,0x61,0xff,0x5f,0x60,0x61,0xff,0x5f,0x60,0x61,0xff,0x5f,0x60,0x61,0xff, // 120-12f
    0x5f,0x60,0x61,0xff,0x5f,0x60,0x61,0xff,0x5f,0x60,0x61,0xff,0x5f,0x60,0x61,0xff, // 130-13f
    0x0a,0xff,0xff,0xff,0x0a,0xff,0xff,0xff,0x0a,0xff,0xff,0xff,0x0a,0xff,0xff,0xff, // 140-14f
    0x0a,0xff,0xff,0xff,0x0a,0xff,0xff,0xff,0x0a,0xff,0xff,0xff,0x0a,0xff,0xff,0xff, // 150-15f
    0x0d,0xff,0xff,0xff,0x0d,0xff,0xff,0xff,0x0d,0xff,0xff,0xff,0x0d,0xff,0xff,0xff, // 160-16f
    0x0d,0xff,0xff,0xff,0x0d,0xff,0xff,0xff,0x0d,0xff,0xff,0xff,0x0d,0xff,0xff,0xff, // 170-17f
    0x3a,0xff,0xff,0xff,0x3a,0xff,0xff,0xff,0x3a,0xff,0xff,0xff,0x3a,0xff,0xff,0xff, // 180-18f
    0x3a,0xff,0xff,0xff,0x3a,0xff,0xff,0xff,0x3a,0xff,0xff,0xff,0x3a,0xff,0xff,0xff, // 190-19f
    0x3a,0xff,0xff,0xff,0x3a,0xff,0xff,0xff,0x3a,0xff,0xff,0xff,0x3a,0xff,0xff,0xff, // 1a0-1af
    0x3a,0xff,0xff,0xff,0x3a,0xff,0xff,0xff,0x3a,0xff,0xff,0xff,0x3a,0xff,0xff,0xff, // 1b0-1bf
    0x3a,0xff,0xff,0xff,0x3a,0xff,0xff,0xff,0x3a,0xff,0xff,0xff,0x3a,0xff,0xff,0xff, // 1c0-1cf
    0x3a,0xff,0xff,0xff,0x3a,0xff,0xff,0xff,0x3a,0xff,0xff,0xff,0x3a,0xff,0xff,0xff, // 1d0-1df
    0x3a,0xff,0xff,0xff,0x3a,0xff,0xff,0xff,0x3a,0xff,0xff,0xff,0x3a,0xff,0xff,0xff, // 1e0-1ef
    0x3a,0xff,0xff,0xff,0x3a,0xff,0xff,0xff,0x3a,0xff,0xff,0xff,0x3a,0xff,0xff,0xff, // 1f0-1ff
    0x03,0x04,0xff,0xff,0x03,0x04,0xff,0xff,0x03,0x04,0xff,0xff,0x03,0x04,0xff,0xff, // 200-20f
    0x25,0xff,0xff,0xff,0x25,0xff,0xff,0xff,0x29,0x2a,0xff,0xff,0x29,0x2a,0xff,0xff, // 210-21f
    0x00,0xff,0xff,0xff,0x00,0xff,0xff,0xff,0x00,0xff,0xff,0xff,0x00,0xff,0xff,0xff, // 220-22f
    0x3b,0xff,0xff,0xff,0x01,0xff,0xff,0xff,0x3b,0xff,0xff,0xff,0x10,0x11,0xff,0xff, // 230-23f
    0x21,0xff,0xff,0xff,0x21,0xff,0xff,0xff,0x21,0xff,0xff,0xff,0x21,0xff,0xff,0xff, // 240-24f
    0x21,0xff,0xff,0xff,0x21,0xff,0xff,0xff,0x21,0xff,0xff,0xff,0x21,0xff,0xff,0xff, // 250-25f
    0x15,0xff,0xff,0xff,0x16,0x17,0xff,0xff,0x1c,0xff,0xff,0xff,0x3e,0x3f,0x7b,0xff, // 260-26f
    0x0c,0xff,0xff,0xff,0x0f,0xff,0xff,0xff,0x40,0xff,0xff,0xff,0x41,0xff,0xff,0xff, // 270-27f
    0x18,0xff,0xff,0xff,0x18,0xff,0xff,0xff,0x19,0xff,0xff,0xff,0x19,0xff,0xff,0xff, // 280-28f
    0x4b,0x4c,0x7e,0xff,0x4b,0x4c,0x7e,0xff,0x48,0x49,0x4a,0x7d,0x48,0x49,0x4a,0x7d, // 290-29f
    0x27,0xff,0xff,0xff,0x27,0xff,0xff,0xff,0x47,0x7c,0xff,0xff,0x47,0x7c,0xff,0xff, // 2a0-2af
    0x4b,0x4c,0x7e,0xff,0x4b,0x4c,0x7e,0xff,0x48,0x49,0x4a,0x7d,0x48,0x49,0x4a,0x7d, // 2b0-2bf
    0x07,0xff,0xff,0xff,0x07,0xff,0xff,0xff,0x07,0xff,0xff,0xff,0x07,0xff,0xff,0xff, // 2c0-2cf
    0x07,0xff,0xff,0xff,0x07,0xff,0xff,0xff,0x07,0xff,0xff,0xff,0x07,0xff,0xff,0xff, // 2d0-2df
    0x07,0xff,0xff,0xff,0x07,0xff,0xff,0xff,0x07,0xff,0xff,0xff,0x07,0xff,0xff,0xff, // 2e0-2ef
    0x07,0xff,0xff,0xff,0x07,0xff,0xff,0xff,0x07,0xff,0xff,0xff,0x07,0xff,0xff,0xff, // 2f0-2ff
    0x33,0xff,0xff,0xff,0x2f,0xff,0xff,0xff,0x33,0xff,0xff,0xff,0x2f,0xff,0xff,0xff, // 300-30f
    0x3c,0xff,0xff,0xff,0x3d,0xff,0xff,0xff,0x05,0xff,0xff,0xff,0x05,0xff,0xff,0xff, // 310-31f
    0x33,0xff,0xff,0xff,0x30,0x31,0xff,0xff,0x33,0xff,0xff,0xff,0x30,0x31,0xff,0xff, // 320-32f
    0x6c,0xff,0xff,0xff,0x6a,0xff,0xff,0xff,0x6b,0xff,0xff,0xff,0x32,0xff,0xff,0xff, // 330-33f
    0x22,0xff,0xff,0xff,0x22,0xff,0xff,0xff,0x23,0x24,0xff,0xff,0x23,0x24,0xff,0xff, // 340-34f
    0x5d,0x5e,0xff,0xff,0x5c,0xff,0xff,0xff,0x28,0xff,0xff,0xff,0x43,0x44,0x45,0x46, // 350-35f
    0x42,0xff,0xff,0xff,0x42,0xff,0xff,0xff,0x42,0xff,0xff,0xff,0x42,0xff,0xff,0xff, // 360-36f
    0x42,0xff,0xff,0xff,0x42,0xff,0xff,0xff,0x42,0xff,0xff,0xff,0x42,0xff,0xff,0xff, // 370-37f
    0x4e,0x4f,0xff,0xff,0x4e,0x4f,0xff,0xff,0x50,0xff,0xff,0xff,0x4d,0x7f,0xff,0xff, // 380-38f
    0x2b,0xff,0xff,0xff,0x2b,0xff,0xff,0xff,0x2c,0xff,0xff,0xff,0x2c,0xff,0xff,0xff, // 390-39f
    0x1f,0x20,0xff,0xff,0x34,0x35,0xff,0xff,0x38,0x39,0xff,0xff,0x34,0x35,0xff,0xff, // 3a0-3af
    0x2d,0xff,0xff,0xff,0x2d,0xff,0xff,0xff,0x2e,0xff,0xff,0xff,0x2e,0xff,0xff,0xff, // 3b0-3bf
    0x26,0xff,0xff,0xff,0x26,0xff,0xff,0xff,0x13,0xff,0xff,0xff,0x14,0xff,0xff,0xff, // 3c0-3cf
    0x54,0x55,0xff,0xff,0x54,0x55,0xff,0xff,0x58,0x59,0xff,0xff,0x58,0x59,0xff,0xff, // 3d0-3df
    0x08,0xff,0xff,0xff,0x08,0xff,0xff,0xff,0x1d,0x1e,0xff,0xff,0x1a,0x1b,0xff,0xff, // 3e0-3ef
    0x36,0xff,0xff,0xff,0x37,0xff,0xff,0xff,0x09,0xff,0xff,0xff,0x09,0xff,0xff,0xff, // 3f0-3ff
    0x66,0x67,0x68,0x69,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 400-40f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 410-41f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 420-42f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 430-43f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 440-44f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 450-45f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 460-46f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 470-47f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0x62,0x63,0x64,0x65,0x6d,0x6e,0x6f,0x70, // 480-48f
    0x71,0x72,0x73,0x74,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 490-49f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 4a0-4af
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 4b0-4bf
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 4c0-4cf
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 4d0-4df
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 4e0-4ef
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 4f0-4ff
    0x75,0x76,0x77,0x78,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 500-50f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 510-51f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 520-52f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 530-53f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 540-54f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 550-55f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 560-56f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 570-57f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 580-58f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 590-59f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 5a0-5af
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 5b0-5bf
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 5c0-5cf
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 5d0-5df
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 5e0-5ef
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 5f0-5ff
    0x79,0x7a,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 600-60f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 610-61f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 620-62f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 630-63f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 640-64f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 650-65f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 660-66f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 670-67f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 680-68f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 690-69f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 6a0-6af
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 6b0-6bf
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 6c0-6cf
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 6d0-6df
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 6e0-6ef
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 6f0-6ff
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 700-70f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 710-71f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 720-72f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 730-73f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 740-74f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 750-75f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 760-76f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 770-77f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 780-78f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 790-79f
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 7a0-7af
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, // 7b0-7bf
    0x26,0xff,0xff,0xff,0x26,0xff,0xff,0xff,0x13,0xff,0xff,0xff,0x14,0xff,0xff,0xff, // 7c0-7cf
    0x56,0x57,0xff,0xff,0x56,0x57,0xff,0xff,0x5a,0x5b,0xff,0xff,0x5a,0x5b,0xff,0xff, // 7d0-7df
    0x08,0xff,0xff,0xff,0x08,0xff,0xff,0xff,0x1d,0x1e,0xff,0xff,0x1a,0x1b,0xff,0xff, // 7e0-7ef
    0x36,0xff,0xff,0xff,0x37,0xff,0xff,0xff,0x09,0xff,0xff,0xff,0x09,0xff,0xff,0xff, // 7f0-7ff
};

const char* const GeneratedCpu::mc_8086_disassembly[512] = {
    "000: R     -> tmpb      4   none  WB,NX     ",
    "001: tmpb  -> M         4   none  RNI       ",
    "002:                    6   W,RNI DD,P0     ",
    "003: IJ    -> tmpa      5   UNC   EAOFFSET  ",
    "004: IND   -> R         4   none  RNI       ",
    "005:",
    "006:",
    "007:",
    "008: M     -> tmpa      1   XI    tmpa      ",
    "009: R     -> tmpb      4   none  WB,NX     ",
    "00A: SIGMA -> M         4   none  RNI      F",
    "00B:                    6   W,RNI DD,P0     ",
    "00C: Q     -> tmpbL     0   L8       2      ",
    "00D: Q     -> tmpbH                         ",
    "00E: M     -> tmpa      1   XI    tmpa, NX  ",
    "00F: SIGMA -> M         4   none  RNI      F",
    "010:                    6   W,RNI DD,P0     ",
    "011:",
    "012:",
    "013:",
    "014: Q     -> tmpbL     0   L8       2      ",
    "015: Q     -> tmpbH                         ",
    "016: tmpb  -> M         4   none  RNI       ",
    "017:                    6   W,RNI DD,P0     ",
    "018: Q     -> tmpbL     0   L8       2      ",
    "019: Q     -> tmpbH                         ",
    "01A: M     -> tmpa      1   XI    tmpa, NX  ",
    "01B: SIGMA -> M         4   none  RNI      F",
    "01C: Q     -> tmpbL     0   L8       2      ",
    "01D: Q     -> tmpbH                         ",
    "01E: tmpb  -> M         4   none  RNI       ",
    "01F: IK    -> tmpa      5   UNC   EAOFFSET  ",
    "020: M     -> tmpb      1   XI    tmpb, NX  ",
    "021: SIGMA -> M         4   none  RNI      F",
    "022:                    6   W,RNI DD,P0     ",
    "023: MP    -> tmpa      5   UNC   EAOFFSET  ",
    "024: SP    -> tmpa      1   DEC2  tmpa      ",
    "025: SIGMA -> IND                           ",
    "026: SIGMA -> SP                            ",
    "027: M     -> OPR       6   W,RNI DS,P0     ",
    "028: SP    -> tmpa      1   DEC2  tmpa      ",
    "029: SIGMA -> IND                           ",
    "02A: SIGMA -> SP                            ",
    "02B: M     -> OPR       6   W,RNI DS,P0     ",
    "02C: SP    -> tmpa      1   DEC2  tmpa      ",
    "02D: SIGMA -> IND                           ",
    "02E: SIGMA -> SP                            ",
    "02F: R     -> OPR       6   W,RNI DS,P0     ",
    "030: SP    -> tmpa      1   DEC2  tmpa      ",
    "031: SIGMA -> IND                           ",
    "032: SIGMA -> SP                            ",
    "033: F     -> OPR       6   W,RNI DS,P0     ",
    "034: SP    -> IND       6   R     DS,P2     ",
    "035: IND   -> SP        4   none  NX        ",
    "036: OPR   -> M         4   none  RNI       ",
    "037: HL    -> tmpa      5   UNC   EAOFFSET  ",
    "038: SP    -> IND       6   R     DS,P2     ",
    "039: IND   -> SP        4   none  NX        ",
    "03A: OPR   -> R         4   none  RNI       ",
    "03B:",
    "03C: SP    -> IND       6   R     DS,P2     ",
    "03D: IND   -> SP        4   none  NX        ",
    "03E: OPR   -> F         4   none  RNI       ",
    "03F:",
    "040: IND   -> tmpa                          ",
    "041: SP    -> IND       6   R     DS,P2     ",
    "042: IND   -> SP                            ",
    "043: tmpa  -> IND       4   none  WB,NX     ",
    "044: OPR   -> M         4   none  RNI       ",
    "045:                    6   W,RNI DD,P0     ",
    "046:",
    "047:",
    "048:",
    "049:",
    "04A:",
    "04B:",
    "04C: M     -> tmpb      1   XI    tmpb, NX  ",
    "04D: SIGMA -> M         4   none  RNI       ",
    "04E:                    6   W,RNI DD,P0     ",
    "04F:",
    "050: M     -> tmpb      1   XI    tmpb, NX  ",
    "051: SIGMA -> M         4   none  RNI      F",
    "052:                    6   W,RNI DD,P0     ",
    "053:",
    "054: XA    -> tmpbL     4   none  NX        ",
    "055: tmpb  -> XA        4   none  RNI       ",
    "056:",
    "057:",
    "058: XA    -> tmpb      1   LRCY  tmpb      ",
    "059: SIGMA -> tmpb      1   RRCY  tmpb      ",
    "05A:                    0   CY       5      ",
    "05B: ZERO  -> DE        4   none  NX        ",
    "05C: SIGMA -> tmpb      4   none  RNI       ",
    "05D: ONES  -> DE        4   none  NX        ",
    "05E: SIGMA -> tmpb      4   none  RNI       ",
    "05F:",
    "060: Q     -> tmpbL                         ",
    "061: Q     -> tmpbH                         ",
    "062: tmpb  -> IND       6   R     DD,P0     ",
    "063: OPR   -> M         4   none  RNI       ",
    "064: Q     -> tmpbL                         ",
    "065: Q     -> tmpbH                         ",
    "066: tmpb  -> IND                           ",
    "067: M     -> OPR       6   W,RNI DD,P0     ",
    "068: IND   -> tmpc      1   INC2  tmpc      ",
    "069: SIGMA -> IND       6   R     DD,P0     ",
    "06A: OPR   -> tmpa      1   DEC2  tmpc      ",
    "06B: SP    -> tmpc      4   none  SUSP      ",
    "06C: SIGMA -> IND       4   none  CORR      ",
    "06D: RC    -> OPR       6   w     DS,M2     ",
    "06E: tmpa  -> RC        1   PASS  tmpc      ",
    "06F: PC    -> OPR       5   UNC   NEARCALL  ",
    "070: Q     -> tmpbL                         ",
    "071: Q     -> tmpbH                         ",
    "072: Q     -> tmpaL     1   DEC2  tmpc      ",
    "073: Q     -> tmpaH     5   UNC   FARCALL   ",
    "074: M     -> tmpb      4   none  SUSP      ",
    "075: SP    -> IND       4   none  CORR      ",
    "076: PC    -> OPR       1   DEC2  tmpc      ",
    "077: tmpb  -> PC        4   FLUSH none      ",
    "078: IND   -> tmpc                          ",
    "079: SIGMA -> IND                           ",
    "07A: SIGMA -> SP        6   W,RNI DS,P0     ",
    "07B:",
    "07C: Q     -> tmpbL                         ",
    "07D: Q     -> tmpbH     1   DEC2  tmpc      ",
    "07E: SP    -> tmpc      4   none  SUSP      ",
    "07F: SIGMA -> IND       4   none  CORR      ",
    "080: PC    -> tmpa      1   ADD   tmpa      ",
    "081: SIGMA -> PC        4   FLUSH none      ",
    "082: IND   -> SP        0   UNC      7      ",
    "083: tmpa  -> OPR       6   W,RNI DS,P0     ",
    "084: M     -> tmpb                          ",
    "085: XA    -> M         4   none  NX        ",
    "086: tmpb  -> XA        4   none  RNI       ",
    "087:",
    "088: M     -> tmpb      1   XI    tmpb, NX  ",
    "089: SIGMA -> M         4   none  RNI      F",
    "08A:                    6   W,RNI DD,P0     ",
    "08B:",
    "08C: ZERO  -> tmpa                          ",
    "08D: BC    -> tmpaL     1   PASS  tmpa      ",
    "08E: M     -> tmpb      0   UNC      4      ",
    "08F: SIGMA -> tmpb      1   DEC   tmpa     F",
    "090: SIGMA -> tmpa      1   XI    tmpb      ",
    "091:                    0   NZ       3      ",
    "092: tmpb  -> M         4   none  RNI       ",
    "093:                    6   W,RNI DD,P0     ",
    "094: M     -> tmpa      1   AND   tmpa      ",
    "095: R     -> tmpb      4   none  NX        ",
    "096: SIGMA -> no dest   4   none  RNI      F",
    "097:",
    "098: Q     -> tmpbL     0   L8       2      ",
    "099: Q     -> tmpbH                         ",
    "09A: M     -> tmpa      1   AND   tmpa, NX  ",
    "09B: SIGMA -> no dest   4   none  RNI      F",
    "09C: Q     -> tmpbL     0   L8       2      ",
    "09D: Q     -> tmpbH                         ",
    "09E: XA    -> tmpa      1   AND   tmpa, NX  ",
    "09F: SIGMA -> no dest   4   none  RNI      F",
    "0A0:                    0   CY       2      ",
    "0A1: ZERO  -> A         4   none  RNI       ",
    "0A2: ONES  -> A         4   none  RNI       ",
    "0A3:",
    "0A4: R     -> tmpa                          ",
    "0A5: M     -> tmpb                          ",
    "0A6: tmpb  -> R         4   none  WB,NX     ",
    "0A7: tmpa  -> M         4   none  RNI       ",
    "0A8:                    6   W,RNI DD,P0     ",
    "0A9:",
    "0AA:",
    "0AB:",
    "0AC: Q     -> tmpbL                         ",
    "0AD: ZERO  -> tmpbH     1   PASS  tmpb      ",
    "0AE: SIGMA -> IND       6   R     D0,P0     ",
    "0AF: OPR   -> M         4   none  RNI       ",
    "0B0: Q     -> tmpbL                         ",
    "0B1: ZERO  -> tmpbH     1   PASS  tmpb      ",
    "0B2: SIGMA -> IND                           ",
    "0B3: XA    -> OPR       6   W,RNI D0,P0     ",
    "0B4: DE    -> IND       6   R     D0,P0     ",
    "0B5: OPR   -> M         4   none  RNI       ",
    "0B6:",
    "0B7:",
    "0B8: DE    -> IND                           ",
    "0B9: XA    -> OPR       6   W,RNI D0,P0     ",
    "0BA:",
    "0BB:",
    "0BC: SP    -> IND       6   R     DS,P2     ",
    "0BD:                    4   none  SUSP      ",
    "0BE: OPR   -> PC        4   FLUSH none      ",
    "0BF: IND   -> SP        4   none  RNI       ",
    "0C0:                    7   UNC   FARRET    ",
    "0C1: IND   -> SP        4   none  RNI       ",
    "0C2: SP    -> IND       6   R     DS,P2     ",
    "0C3:                    4   none  SUSP      ",
    "0C4: OPR   -> PC        0   X0       6      ",
    "0C5:                    4   FLUSH RTN       ",
    "0C6:                    6   R     DS,P2     ",
    "0C7: OPR   -> RC        4   FLUSH RTN       ",
    "0C8:                    7   UNC   FARRET    ",
    "0C9:                    6   R     DS,P2     ",
    "0CA: OPR   -> F                             ",
    "0CB: IND   -> SP        4   none  RNI       ",
    "0CC: Q     -> tmpaL     1   ADD   tmpa      ",
    "0CD: Q     -> tmpaH     7   UNC   FARRET    ",
    "0CE: IND   -> tmpb                          ",
    "0CF: SIGMA -> SP        4   none  RNI       ",
    "0D0: Q     -> tmpbL     0   L8       2      ",
    "0D1: Q     -> tmpbH                         ",
    "0D2:                    4   none  SUSP      ",
    "0D3:                    4   none  CORR      ",
    "0D4: PC    -> tmpa      1   ADD   tmpa      ",
    "0D5: SIGMA -> PC        4   FLUSH RNI       ",
    "0D6:",
    "0D7:",
    "0D8:                    4   none  SUSP      ",
    "0D9: M     -> PC        4   FLUSH RNI       ",
    "0DA:",
    "0DB:",
    "0DC: IND   -> tmpc      1   INC2  tmpc      ",
    "0DD: SIGMA -> IND       4   none  SUSP      ",
    "0DE: tmpb  -> PC        6   R     DD,P0     ",
    "0DF: OPR   -> RC        4   FLUSH RNI       ",
    "0E0: Q     -> tmpbL                         ",
    "0E1: Q     -> tmpbH                         ",
    "0E2: Q     -> tmpaL                         ",
    "0E3: Q     -> tmpaH                         ",
    "0E4:                    4   none  SUSP      ",
    "0E5: tmpb  -> PC                            ",
    "0E6: tmpa  -> RC        4   FLUSH RNI       ",
    "0E7:",
    "0E8: Q     -> tmpbL                         ",
    "0E9:                    5   XC    RELJMP    ",
    "0EA:                    4   none  RNI       ",
    "0EB:",
    "0EC: R     -> M         4   none  RNI       ",
    "0ED:                    6   W,RNI DD,P0     ",
    "0EE:",
    "0EF:",
    "0F0: OPR   -> R                             ",
    "0F1: IND   -> tmpc      1   INC2  tmpc      ",
    "0F2: SIGMA -> IND       6   R     DD,P0     ",
    "0F3: OPR   -> RA        4   none  RNI       ",
    "0F4: OPR   -> R                             ",
    "0F5: IND   -> tmpc      1   INC2  tmpc      ",
    "0F6: SIGMA -> IND       6   R     DD,P0     ",
    "0F7: OPR   -> RD        4   none  RNI       ",
    "0F8:                    0   TEST     3      ",
    "0F9:                    4   WAIT  none      ",
    "0FA:                    4   none  RNI       ",
    "0FB:                    0   INT      5      ",
    "0FC:                    0   UNC      0      ",
    "0FD:                    4   none  SUSP      ",
    "0FE:                    4   none  CORR      ",
    "0FF: PC    -> tmpc      1   DEC   tmpc      ",
    "100:                                        ",
    "101: F     -> tmpa                          ",
    "102: X     -> tmpaL     4   none  NX        ",
    "103: tmpa  -> F         4   none  RNI       ",
    "104:                    4   none  NX        ",
    "105: F     -> X         4   none  RNI       ",
    "106:",
    "107:",
    "108:                    4   none  RNI       ",
    "109:",
    "10A:",
    "10B:",
    "10C: ZERO  -> tmpa                          ",
    "10D: XA    -> tmpaL                         ",
    "10E: HL    -> tmpb      1   ADD   tmpa      ",
    "10F: SIGMA -> IND       6   R     DD,P0     ",
    "110: OPR   -> A         4   none  RNI       ",
    "111:                                        ",
    "112: BC    -> tmpc      1   PASS  tmpc      ",
    "113: SIGMA -> no dest   1   DEC   tmpc      ",
    "114:                    0   NZ      10      ",
    "115:                    4   none  RNI       ",
    "116:                    4   none  RTN       ",
    "117:                                        ",
    "118: tmpc  -> BC        4   none  SUSP      ",
    "119:                    4   none  CORR      ",
    "11A: PC    -> tmpb      1   DEC2  tmpb      ",
    "11B: SIGMA -> PC        4   FLUSH RNI       ",
    "11C: IK    -> IND       7   F1    RPTS      ",
    "11D: M     -> OPR       6   w     DA,BL     ",
    "11E: IND   -> IK        0   NF1      5      ",
    "11F: SIGMA -> tmpc      5   INT   RPTI      ",
    "120:                    7   F1    RPTS      ",
    "121: M     -> tmpa      0   X0       5      ",
    "122: IJ    -> IND       6   R     DD,BL     ",
    "123: IND   -> IJ                            ",
    "124: OPR   -> tmpa                          ",
    "125: IK    -> IND       6   R     DA,BL     ",
    "126: OPR   -> tmpb      1   SUBT  tmpa      ",
    "127: SIGMA -> no dest   1   DEC   tmpc     F",
    "128: IND   -> IK        0   NF1     12      ",
    "129: SIGMA -> BC        0   F1ZZ    12      ",
    "12A: SIGMA -> tmpc      5   INT   RPTI      ",
    "12B:                    0   NZ       1      ",
    "12C:                    7   F1    RPTS      ",
    "12D: IJ    -> IND       6   R     DD,BL     ",
    "12E: IND   -> IJ        0   X0       8      ",
    "12F: IK    -> IND       6   w     DA,BL     ",
    "130: IND   -> IK        0   NF1      7      ",
    "131: SIGMA -> tmpc      5   INT   RPTI      ",
    "132: tmpc  -> BC        0   NZ       1      ",
    "133:                    4   none  RNI       ",
    "134: BC    -> tmpc      1   PASS  tmpc      ",
    "135: SIGMA -> no dest                       ",
    "136: Q     -> tmpbL     0   NZ       4      ",
    "137:                    5   UNC   RELJMP    ",
    "138: BC    -> tmpc      1   DEC   tmpc      ",
    "139: SIGMA -> BC                            ",
    "13A: Q     -> tmpbL     0   F1ZZ     4      ",
    "13B:                    5   NZ    RELJMP    ",
    "13C:                    4   none  RNI       ",
    "13D:",
    "13E:",
    "13F:",
    "140: BC    -> tmpc      1   DEC   tmpc      ",
    "141: SIGMA -> BC                            ",
    "142: Q     -> tmpbL     5   NZ    RELJMP    ",
    "143:                    4   none  RNI       ",
    "144: A     -> tmpaL     1   XI    tmpa      ",
    "145: ONES  -> tmpb                          ",
    "146: SIGMA -> A         1   ADD   tmpa, NX F",
    "147:                    4   none  RNI       ",
    "148: A     -> tmpaL     1   XI    tmpa      ",
    "149: ONES  -> tmpb                          ",
    "14A: SIGMA -> A         1   DEC   tmpb     F",
    "14B:                    0   X0       5      ",
    "14C:                    1   INC   tmpb      ",
    "14D: X     -> tmpb      0   NCY      7      ",
    "14E: SIGMA -> X         4   none  RNI       ",
    "14F:                    4   none  RNI       ",
    "150: A     -> tmpc      1   LRCY  tmpc      ",
    "151: M     -> tmpb      7   X0    PREIMUL   ",
    "152:                    7   UNC   CORX      ",
    "153:                    7   F1    NEGATE    ",
    "154:                    7   X0    IMULCOF   ",
    "155: tmpc  -> A         0   X0       7      ",
    "156:                    7   UNC   MULCOF    ",
    "157: tmpa  -> X         4   none  RNI       ",
    "158: XA    -> tmpc      1   LRCY  tmpc      ",
    "159: M     -> tmpb      7   X0    PREIMUL   ",
    "15A:                    7   UNC   CORX      ",
    "15B:                    7   F1    NEGATE    ",
    "15C:                    7   X0    IMULCOF   ",
    "15D: tmpc  -> XA        0   X0       7      ",
    "15E:                    7   UNC   MULCOF    ",
    "15F: tmpa  -> DE        4   none  RNI       ",
    "160: X     -> tmpa                          ",
    "161: A     -> tmpc      1   LRCY  tmpa      ",
    "162: M     -> tmpb      7   X0    PREIDIV   ",
    "163:                    7   UNC   CORD      ",
    "164:                    1   COM1  tmpc      ",
    "165: X     -> tmpb      7   X0    POSTIDIV  ",
    "166: SIGMA -> A         4   none  NX        ",
    "167: tmpa  -> X         4   none  RNI       ",
    "168: DE    -> tmpa                          ",
    "169: XA    -> tmpc      1   LRCY  tmpa      ",
    "16A: M     -> tmpb      7   X0    PREIDIV   ",
    "16B:                    7   UNC   CORD      ",
    "16C:                    1   COM1  tmpc      ",
    "16D: DE    -> tmpb      7   X0    POSTIDIV  ",
    "16E: SIGMA -> XA        4   none  NX        ",
    "16F: tmpa  -> DE        4   none  RNI       ",
    "170: Q     -> tmpc                          ",
    "171: X     -> tmpb      7   UNC   CORX      ",
    "172: A     -> tmpb      1   ADD   tmpc      ",
    "173: ZERO  -> X         5   UNC   AAEND     ",
    "174: Q     -> tmpb                          ",
    "175: ZERO  -> tmpa                          ",
    "176: A     -> tmpc      7   UNC   CORD      ",
    "177:                    1   COM1  tmpc      ",
    "178: SIGMA -> X         1   PASS  tmpa, NX  ",
    "179: SIGMA -> A         4   none  RNI      F",
    "17A:",
    "17B:",
    "17C: M     -> tmpb      1   XI    tmpb, NX  ",
    "17D: SIGMA -> M         4   none  RNI      F",
    "17E:                                        ",
    "17F: ZERO  -> tmpa      1   RRCY  tmpc      ",
    "180: SIGMA -> tmpc      4   MAXC  none      ",
    "181:                    0   NCY      8      ",
    "182:                    1   ADD   tmpa      ",
    "183: SIGMA -> tmpa                         F",
    "184:                    1   RRCY  tmpa      ",
    "185: SIGMA -> tmpa      1   RRCY  tmpc      ",
    "186: SIGMA -> tmpc      0   NCZ      5      ",
    "187:                    4   none  RTN       ",
    "188:                    1   SUBT  tmpa      ",
    "189: SIGMA -> no dest   4   MAXC  none     F",
    "18A:                    5   NCY   INT0      ",
    "18B:                    1   LRCY  tmpc      ",
    "18C: SIGMA -> tmpc      1   LRCY  tmpa      ",
    "18D: SIGMA -> tmpa      1   SUBT  tmpa      ",
    "18E:                    0   CY      13      ",
    "18F: SIGMA -> no dest                      F",
    "190:                    0   NCY     14      ",
    "191:                    0   NCZ      3      ",
    "192:                    1   LRCY  tmpc      ",
    "193: SIGMA -> tmpc                          ",
    "194: SIGMA -> no dest   4   none  RTN       ",
    "195:                    4   RCY   none      ",
    "196: SIGMA -> tmpa      0   NCZ      3      ",
    "197:                    0   UNC     10      ",
    "198: CR    -> OPR       0   UNC      5      ",
    "199: CR    -> OPR       0   UNC      5      ",
    "19A: ZERO  -> IND       6   IRQ   D0,P0     ",
    "19B:                    4   none  SUSP      ",
    "19C:                    6   IRQ   D0,P0     ",
    "19D: OPR   -> tmpbL     4   none  SUSP      ",
    "19E: ZERO  -> tmpbH     1   ADD   tmpb      ",
    "19F: SIGMA -> tmpb                          ",
    "1A0: SIGMA -> IND       6   R     D0,P2     ",
    "1A1: OPR   -> tmpb      1   DEC2  tmpc      ",
    "1A2: SP    -> tmpc      6   R     D0,P0     ",
    "1A3: OPR   -> tmpa                          ",
    "1A4: F     -> OPR       4   CITF  none      ",
    "1A5: SIGMA -> IND       6   w     DS,P0     ",
    "1A6: IND   -> tmpc      5   UNC   FARCALL2  ",
    "1A7: CR    -> OPR       0   UNC      5      ",
    "1A8: Q     -> tmpb                          ",
    "1A9: tmpb  -> OPR       5   UNC   INTR      ",
    "1AA:",
    "1AB:",
    "1AC:                                        ",
    "1AD:                    0   OF       3      ",
    "1AE:                    4   none  RNI       ",
    "1AF: CR    -> OPR       5   UNC   INTR      ",
    "1B0:                    0   UNC      2      ",
    "1B1:                                        ",
    "1B2: CR    -> OPR       5   UNC   INTR      ",
    "1B3:",
    "1B4: SIGMA -> no dest                       ",
    "1B5:                    0   NCY      7      ",
    "1B6:                    1   NEG   tmpc      ",
    "1B7: SIGMA -> tmpc      1   COM1  tmpa     F",
    "1B8:                    0   CY       6      ",
    "1B9:                    1   NEG   tmpa      ",
    "1BA: SIGMA -> tmpa      4   CF1   none      ",
    "1BB:                    1   LRCY  tmpb      ",
    "1BC: SIGMA -> no dest   1   NEG   tmpb      ",
    "1BD:                    0   NCY     11      ",
    "1BE: SIGMA -> tmpb      4   CF1   RTN       ",
    "1BF:                    4   none  RTN       ",
    "1C0: SIGMA -> no dest   1   NEG   tmpc      ",
    "1C1:                    0   NCY      7      ",
    "1C2: SIGMA -> tmpc      4   CF1   none      ",
    "1C3:                    0   UNC      7      ",
    "1C4:                    5   NCY   INT0      ",
    "1C5:                    1   LRCY  tmpb      ",
    "1C6: SIGMA -> no dest   1   NEG   tmpa      ",
    "1C7:                    0   NCY      5      ",
    "1C8: SIGMA -> tmpa                          ",
    "1C9:                    1   INC   tmpc      ",
    "1CA:                    0   F1       8      ",
    "1CB:                    1   COM1  tmpc      ",
    "1CC:                    4   CCOF  RTN       ",
    "1CD: ZERO  -> tmpb      1   LRCY  tmpc      ",
    "1CE: SIGMA -> no dest   1   ADC   tmpa      ",
    "1CF: SIGMA -> no dest                      F",
    "1D0:                    0   Z        8      ",
    "1D1:                    4   SCOF  RTN       ",
    "1D2:                    1   PASS  tmpa      ",
    "1D3: SIGMA -> no dest   0   UNC     12     F",
    "1D4: HL    -> tmpa                          ",
    "1D5: IJ    -> tmpb                          ",
    "1D6: SIGMA -> tmpa      5   UNC   EAOFFSET  ",
    "1D7: MP    -> tmpa                          ",
    "1D8: IK    -> tmpb                          ",
    "1D9: SIGMA -> tmpa      5   UNC   EAOFFSET  ",
    "1DA: HL    -> tmpa      0   UNC      4      ",
    "1DB: MP    -> tmpa      0   UNC      1      ",
    "1DC: Q     -> tmpaL                         ",
    "1DD: Q     -> tmpaH     5   UNC   EAFINISH  ",
    "1DE: Q     -> tmpbL     0   MOD1    12      ",
    "1DF: Q     -> tmpbH                         ",
    "1E0: SIGMA -> tmpa      5   UNC   EAFINISH  ",
    "1E1: tmpa  -> IND       6   R     DD,P0     ",
    "1E2: OPR   -> tmpb      4   none  RTN       ",
    "1E3: tmpa  -> IND       4   none  RTN       ",
    "1E4: ZERO  -> RD        4   none  SUSP      ",
    "1E5: ONES  -> RC                            ",
    "1E6: ZERO  -> PC        4   FLUSH none      ",
    "1E7: ZERO  -> F                             ",
    "1E8: ZERO  -> RA                            ",
    "1E9: ZERO  -> RS        4   none  RNI       ",
    "1EA:",
    "1EB:",
    "1EC: SIGMA -> PC        4   FLUSH RNI       ",
    "1ED:",
    "1EE:",
    "1EF:",
    "1F0: tmpc  -> BC        0   NZ       1      ",
    "1F1:                    4   none  RNI       ",
    "1F2:",
    "1F3:",
    "1F4:                    4   none  RNI       ",
    "1F5:",
    "1F6:",
    "1F7:",
    "1F8: OPR   -> M         0   F1       5      ",
    "1F9:                    4   none  RNI       ",
    "1FA: IND   -> tmpaL     1   LRCY  tmpc     F",
    "1FB:",
    "1FC:                    4   none  RNI       ",
    "1FD:",
    "1FE: A     -> tmpa      5   INT   FARCALL2  ",
    "1FF: B     -> E         5   UNC   INTR     F",
};

const char* const GeneratedCpu::mc_8088_disassembly[512] = {
    "000: R     -> tmpb      4   none  WB,NX     ",
    "001: tmpb  -> M         4   none  RNI       ",
    "002:                    6   W,RNI DD,P0     ",
    "003: IJ    -> tmpa      5   UNC   EAOFFSET  ",
    "004: IND   -> R         4   none  RNI       ",
    "005:",
    "006:",
    "007:",
    "008: M     -> tmpa      1   XI    tmpa      ",
    "009: R     -> tmpb      4   none  WB,NX     ",
    "00A: SIGMA -> M         4   none  RNI      F",
    "00B:                    6   W,RNI DD,P0     ",
    "00C: Q     -> tmpbL     0   L8       2      ",
    "00D: Q     -> tmpbH                         ",
    "00E: M     -> tmpa      1   XI    tmpa, NX  ",
    "00F: SIGMA -> M         4   none  RNI      F",
    "010:                    6   W,RNI DD,P0     ",
    "011:",
    "012:",
    "013:",
    "014: Q     -> tmpbL     0   L8       2      ",
    "015: Q     -> tmpbH                         ",
    "016: tmpb  -> M         4   none  RNI       ",
    "017:                    6   W,RNI DD,P0     ",
    "018: Q     -> tmpbL     0   L8       2      ",
    "019: Q     -> tmpbH                         ",
    "01A: M     -> tmpa      1   XI    tmpa, NX  ",
    "01B: SIGMA -> M         4   none  RNI      F",
    "01C: Q     -> tmpbL     0   L8       2      ",
    "01D: Q     -> tmpbH                         ",
    "01E: tmpb  -> M         4   none  RNI       ",
    "01F: IK    -> tmpa      5   UNC   EAOFFSET  ",
    "020: M     -> tmpb      1   XI    tmpb, NX  ",
    "021: SIGMA -> M         4   none  RNI      F",
    "022:                    6   W,RNI DD,P0     ",
    "023: MP    -> tmpa      5   UNC   EAOFFSET  ",
    "024: SP    -> tmpa      1   DEC2  tmpa      ",
    "025: SIGMA -> IND                           ",
    "026: SIGMA -> SP                            ",
    "027: M     -> OPR       6   W,RNI DS,P0     ",
    "028: SP    -> tmpa      1   DEC2  tmpa      ",
    "029: SIGMA -> IND                           ",
    "02A: SIGMA -> SP                            ",
    "02B: M     -> OPR       6   W,RNI DS,P0     ",
    "02C: SP    -> tmpa      1   DEC2  tmpa      ",
    "02D: SIGMA -> IND                           ",
    "02E: SIGMA -> SP                            ",
    "02F: R     -> OPR       6   W,RNI DS,P0     ",
    "030: SP    -> tmpa      1   DEC2  tmpa      ",
    "031: SIGMA -> IND                           ",
    "032: SIGMA -> SP                            ",
    "033: F     -> OPR       6   W,RNI DS,P0     ",
    "034: SP    -> IND       6   R     DS,P2     ",
    "035: IND   -> SP        4   none  NX        ",
    "036: OPR   -> M         4   none  RNI       ",
    "037: HL    -> tmpa      5   UNC   EAOFFSET  ",
    "038: SP    -> IND       6   R     DS,P2     ",
    "039: IND   -> SP        4   none  NX        ",
    "03A: OPR   -> R         4   none  RNI       ",
    "03B:",
    "03C: SP    -> IND       6   R     DS,P2     ",
    "03D: IND   -> SP        4   none  NX        ",
    "03E: OPR   -> F         4   none  RNI       ",
    "03F:",
    "040: IND   -> tmpa                          ",
    "041: SP    -> IND       6   R     DS,P2     ",
    "042: IND   -> SP                            ",
    "043: tmpa  -> IND       4   none  WB,NX     ",
    "044: OPR   -> M         4   none  RNI       ",
    "045:                    6   W,RNI DD,P0     ",
    "046:",
    "047:",
    "048:",
    "049:",
    "04A:",
    "04B:",
    "04C: M     -> tmpb      1   XI    tmpb, NX  ",
    "04D: SIGMA -> M         4   none  RNI       ",
    "04E:                    6   W,RNI DD,P0     ",
    "04F:",
    "050: M     -> tmpb      1   XI    tmpb, NX  ",
    "051: SIGMA -> M         4   none  RNI      F",
    "052:                    6   W,RNI DD,P0     ",
    "053:",
    "054: XA    -> tmpbL     4   none  NX        ",
    "055: tmpb  -> XA        4   none  RNI       ",
    "056:",
    "057:",
    "058: XA    -> tmpb      1   LRCY  tmpb      ",
    "059: SIGMA -> tmpb      1   RRCY  tmpb      ",
    "05A:                    0   CY       5      ",
    "05B: ZERO  -> DE        4   none  NX        ",
    "05C: SIGMA -> tmpb      4   none  RNI       ",
    "05D: ONES  -> DE        4   none  NX        ",
    "05E: SIGMA -> tmpb      4   none  RNI       ",
    "05F:",
    "060: Q     -> tmpbL                         ",
    "061: Q     -> tmpbH                         ",
    "062: tmpb  -> IND       6   R     DD,P0     ",
    "063: OPR   -> M         4   none  RNI       ",
    "064: Q     -> tmpbL                         ",
    "065: Q     -> tmpbH                         ",
    "066: tmpb  -> IND                           ",
    "067: M     -> OPR       6   W,RNI DD,P0     ",
    "068: IND   -> tmpc      1   INC2  tmpc      ",
    "069: SIGMA -> IND       6   R     DD,P0     ",
    "06A: OPR   -> tmpa      1   DEC2  tmpc      ",
    "06B: SP    -> tmpc      4   none  SUSP      ",
    "06C: SIGMA -> IND       4   none  CORR      ",
    "06D: RC    -> OPR       6   w     DS,M2     ",
    "06E: tmpa  -> RC        1   PASS  tmpc      ",
    "06F: PC    -> OPR       5   UNC   NEARCALL  ",
    "070: Q     -> tmpbL                         ",
    "071: Q     -> tmpbH                         ",
    "072: Q     -> tmpaL     1   DEC2  tmpc      ",
    "073: Q     -> tmpaH     5   UNC   FARCALL   ",
    "074: M     -> tmpb      4   none  SUSP      ",
    "075: SP    -> IND       4   none  CORR      ",
    "076: PC    -> OPR       1   DEC2  tmpc      ",
    "077: tmpb  -> PC        4   FLUSH none      ",
    "078: IND   -> tmpc                          ",
    "079: SIGMA -> IND                           ",
    "07A: SIGMA -> SP        6   W,RNI DS,P0     ",
    "07B:",
    "07C: Q     -> tmpbL                         ",
    "07D: Q     -> tmpbH     1   DEC2  tmpc      ",
    "07E: SP    -> tmpc      4   none  SUSP      ",
    "07F: SIGMA -> IND       4   none  CORR      ",
    "080: PC    -> tmpa      1   ADD   tmpa      ",
    "081: SIGMA -> PC        4   FLUSH none      ",
    "082: IND   -> SP        0   UNC      7      ",
    "083: tmpa  -> OPR       6   W,RNI DS,P0     ",
    "084: M     -> tmpb                          ",
    "085: XA    -> M         4   none  NX        ",
    "086: tmpb  -> XA        4   none  RNI       ",
    "087:",
    "088: M     -> tmpb      1   XI    tmpb, NX  ",
    "089: SIGMA -> M         4   none  RNI      F",
    "08A:                    6   W,RNI DD,P0     ",
    "08B:",
    "08C: ZERO  -> tmpa                          ",
    "08D: BC    -> tmpaL     1   PASS  tmpa      ",
    "08E: M     -> tmpb      0   UNC      4      ",
    "08F: SIGMA -> tmpb      1   DEC   tmpa     F",
    "090: SIGMA -> tmpa      1   XI    tmpb      ",
    "091:                    0   NZ       3      ",
    "092: tmpb  -> M         4   none  RNI       ",
    "093:                    6   W,RNI DD,P0     ",
    "094: M     -> tmpa      1   AND   tmpa      ",
    "095: R     -> tmpb      4   none  NX        ",
    "096: SIGMA -> no dest   4   none  RNI      F",
    "097:",
    "098: Q     -> tmpbL     0   L8       2      ",
    "099: Q     -> tmpbH                         ",
    "09A: M     -> tmpa      1   AND   tmpa, NX  ",
    "09B: SIGMA -> no dest   4   none  RNI      F",
    "09C: Q     -> tmpbL     0   L8       2      ",
    "09D: Q     -> tmpbH                         ",
    "09E: XA    -> tmpa      1   AND   tmpa, NX  ",
    "09F: SIGMA -> no dest   4   none  RNI      F",
    "0A0:                    0   CY       2      ",
    "0A1: ZERO  -> A         4   none  RNI       ",
    "0A2: ONES  -> A         4   none  RNI       ",
    "0A3:",
    "0A4: R     -> tmpa                          ",
    "0A5: M     -> tmpb                          ",
    "0A6: tmpb  -> R         4   none  WB,NX     ",
    "0A7: tmpa  -> M         4   none  RNI       ",
    "0A8:                    6   W,RNI DD,P0     ",
    "0A9:",
    "0AA:",
    "0AB:",
    "0AC: Q     -> tmpbL                         ",
    "0AD: ZERO  -> tmpbH     1   PASS  tmpb      ",
    "0AE: SIGMA -> IND       6   R     D0,P0     ",
    "0AF: OPR   -> M         4   none  RNI       ",
    "0B0: Q     -> tmpbL                         ",
    "0B1: ZERO  -> tmpbH     1   PASS  tmpb      ",
    "0B2: SIGMA -> IND                           ",
    "0B3: XA    -> OPR       6   W,RNI D0,P0     ",
    "0B4: DE    -> IND       6   R     D0,P0     ",
    "0B5: OPR   -> M         4   none  RNI       ",
    "0B6:",
    "0B7:",
    "0B8: DE    -> IND                           ",
    "0B9: XA    -> OPR       6   W,RNI D0,P0     ",
    "0BA:",
    "0BB:",
    "0BC: SP    -> IND       6   R     DS,P2     ",
    "0BD:                    4   none  SUSP      ",
    "0BE: OPR   -> PC        4   FLUSH none      ",
    "0BF: IND   -> SP        4   none  RNI       ",
    "0C0:                    7   UNC   FARRET    ",
    "0C1: IND   -> SP        4   none  RNI       ",
    "0C2: SP    -> IND       6   R     DS,P2     ",
    "0C3:                    4   none  SUSP      ",
    "0C4: OPR   -> PC        0   X0       6      ",
    "0C5:                    4   FLUSH RTN       ",
    "0C6:                    6   R     DS,P2     ",
    "0C7: OPR   -> RC        4   FLUSH RTN       ",
    "0C8:                    7   UNC   FARRET    ",
    "0C9:                    6   R     DS,P2     ",
    "0CA: OPR   -> F                             ",
    "0CB: IND   -> SP        4   none  RNI       ",
    "0CC: Q     -> tmpaL     1   ADD   tmpa      ",
    "0CD: Q     -> tmpaH     7   UNC   FARRET    ",
    "0CE: IND   -> tmpb                          ",
    "0CF: SIGMA -> SP        4   none  RNI       ",
    "0D0: Q     -> tmpbL     0   L8       2      ",
    "0D1: Q     -> tmpbH                         ",
    "0D2:                    4   none  SUSP      ",
    "0D3:                    4   none  CORR      ",
    "0D4: PC    -> tmpa      1   ADD   tmpa      ",
    "0D5: SIGMA -> PC        4   FLUSH RNI       ",
    "0D6:",
    "0D7:",
    "0D8:                    4   none  SUSP      ",
    "0D9: M     -> PC        4   FLUSH RNI       ",
    "0DA:",
    "0DB:",
    "0DC: IND   -> tmpc      1   INC2  tmpc      ",
    "0DD: SIGMA -> IND       4   none  SUSP      ",
    "0DE: tmpb  -> PC        6   R     DD,P0     ",
    "0DF: OPR   -> RC        4   FLUSH RNI       ",
    "0E0: Q     -> tmpbL                         ",
    "0E1: Q     -> tmpbH                         ",
    "0E2: Q     -> tmpaL                         ",
    "0E3: Q     -> tmpaH                         ",
    "0E4:                    4   none  SUSP      ",
    "0E5: tmpb  -> PC                            ",
    "0E6: tmpa  -> RC        4   FLUSH RNI       ",
    "0E7:",
    "0E8: Q     -> tmpbL                         ",
    "0E9:                    5   XC    RELJMP    ",
    "0EA:                    4   none  RNI       ",
    "0EB:",
    "0EC: R     -> M         4   none  RNI       ",
    "0ED:                    6   W,RNI DD,P0     ",
    "0EE:",
    "0EF:",
    "0F0: OPR   -> R                             ",
    "0F1: IND   -> tmpc      1   INC2  tmpc      ",
    "0F2: SIGMA -> IND       6   R     DD,P0     ",
    "0F3: OPR   -> RA        4   none  RNI       ",
    "0F4: OPR   -> R                             ",
    "0F5: IND   -> tmpc      1   INC2  tmpc      ",
    "0F6: SIGMA -> IND       6   R     DD,P0     ",
    "0F7: OPR   -> RD        4   none  RNI       ",
    "0F8:                    0   TEST     3      ",
    "0F9:                    4   WAIT  none      ",
    "0FA:                    4   none  RNI       ",
    "0FB:                    0   INT      5      ",
    "0FC:                    0   UNC      0      ",
    "0FD:                    4   none  SUSP      ",
    "0FE:                    4   none  CORR      ",
    "0FF: PC    -> tmpc      1   DEC   tmpc      ",
    "100:                                        ",
    "101: F     -> tmpa                          ",
    "102: X     -> tmpaL     4   none  NX        ",
    "103: tmpa  -> F         4   none  RNI       ",
    "104:                    4   none  NX        ",
    "105: F     -> X         4   none  RNI       ",
    "106:",
    "107:",
    "108:                    4   none  RNI       ",
    "109:",
    "10A:",
    "10B:",
    "10C: ZERO  -> tmpa                          ",
    "10D: XA    -> tmpaL                         ",
    "10E: HL    -> tmpb      1   ADD   tmpa      ",
    "10F: SIGMA -> IND       6   R     DD,P0     ",
    "110: OPR   -> A         4   none  RNI       ",
    "111:                                        ",
    "112: BC    -> tmpc      1   PASS  tmpc      ",
    "113: SIGMA -> no dest   1   DEC   tmpc      ",
    "114:                    0   NZ      10      ",
    "115:                    4   none  RNI       ",
    "116:                    4   none  RTN       ",
    "117:                                        ",
    "118: tmpc  -> BC        4   none  SUSP      ",
    "119:                    4   none  CORR      ",
    "11A: PC    -> tmpb      1   DEC2  tmpb      ",
    "11B: SIGMA -> PC        4   FLUSH RNI       ",
    "11C: IK    -> IND       7   F1    RPTS      ",
    "11D: M     -> OPR       6   w     DA,BL     ",
    "11E: IND   -> IK        0   NF1      5      ",
    "11F: SIGMA -> tmpc      5   INT   RPTI      ",
    "120:                    7   F1    RPTS      ",
    "121: M     -> tmpa      0   X0       5      ",
    "122: IJ    -> IND       6   R     DD,BL     ",
    "123: IND   -> IJ                            ",
    "124: OPR   -> tmpa                          ",
    "125: IK    -> IND       6   R     DA,BL     ",
    "126: OPR   -> tmpb      1   SUBT  tmpa      ",
    "127: SIGMA -> no dest   1   DEC   tmpc     F",
    "128: IND   -> IK        0   NF1     12      ",
    "129: SIGMA -> BC        0   F1ZZ    12      ",
    "12A: SIGMA -> tmpc      5   INT   RPTI      ",
    "12B:                    0   NZ       1      ",
    "12C:                    7   F1    RPTS      ",
    "12D: IJ    -> IND       6   R     DD,BL     ",
    "12E: IND   -> IJ        0   X0       8      ",
    "12F: IK    -> IND       6   w     DA,BL     ",
    "130: IND   -> IK        0   NF1      7      ",
    "131: SIGMA -> tmpc      5   INT   RPTI      ",
    "132: tmpc  -> BC        0   NZ       1      ",
    "133:                    4   none  RNI       ",
    "134: BC    -> tmpc      1   PASS  tmpc      ",
    "135: SIGMA -> no dest                       ",
    "136: Q     -> tmpbL     0   NZ       4      ",
    "137:                    5   UNC   RELJMP    ",
    "138: BC    -> tmpc      1   DEC   tmpc      ",
    "139: SIGMA -> BC                            ",
    "13A: Q     -> tmpbL     0   F1ZZ     4      ",
    "13B:                    5   NZ    RELJMP    ",
    "13C:                    4   none  RNI       ",
    "13D:",
    "13E:",
    "13F:",
    "140: BC    -> tmpc      1   DEC   tmpc      ",
    "141: SIGMA -> BC                            ",
    "142: Q     -> tmpbL     5   NZ    RELJMP    ",
    "143:                    4   none  RNI       ",
    "144: A     -> tmpaL     1   XI    tmpa      ",
    "145: ONES  -> tmpb                          ",
    "146: SIGMA -> A         1   ADD   tmpa, NX F",
    "147:                    4   none  RNI       ",
    "148: A     -> tmpaL     1   XI    tmpa      ",
    "149: ONES  -> tmpb                          ",
    "14A: SIGMA -> A         1   DEC   tmpb     F",
    "14B:                    0   X0       5      ",
    "14C:                    1   INC   tmpb      ",
    "14D: X     -> tmpb      0   NCY      7      ",
    "14E: SIGMA -> X         4   none  RNI       ",
    "14F:                    4   none  RNI       ",
    "150: A     -> tmpc      1   LRCY  tmpc      ",
    "151: M     -> tmpb      7   X0    PREIMUL   ",
    "152:                    7   UNC   CORX      ",
    "153:                    7   F1    NEGATE    ",
    "154:                    7   X0    IMULCOF   ",
    "155: tmpc  -> A         0   X0       7      ",
    "156:                    7   UNC   MULCOF    ",
    "157: tmpa  -> X         4   none  RNI       ",
    "158: XA    -> tmpc      1   LRCY  tmpc      ",
    "159: M     -> tmpb      7   X0    PREIMUL   ",
    "15A:                    7   UNC   CORX      ",
    "15B:                    7   F1    NEGATE    ",
    "15C:                    7   X0    IMULCOF   ",
    "15D: tmpc  -> XA        0   X0       7      ",
    "15E:                    7   UNC   MULCOF    ",
    "15F: tmpa  -> DE        4   none  RNI       ",
    "160: X     -> tmpa                          ",
    "161: A     -> tmpc      1   LRCY  tmpa      ",
    "162: M     -> tmpb      7   X0    PREIDIV   ",
    "163:                    7   UNC   CORD      ",
    "164:                    1   COM1  tmpc      ",
    "165: X     -> tmpb      7   X0    POSTIDIV  ",
    "166: SIGMA -> A         4   none  NX        ",
    "167: tmpa  -> X         4   none  RNI       ",
    "168: DE    -> tmpa                          ",
    "169: XA    -> tmpc      1   LRCY  tmpa      ",
    "16A: M     -> tmpb      7   X0    PREIDIV   ",
    "16B:                    7   UNC   CORD      ",
    "16C:                    1   COM1  tmpc      ",
    "16D: DE    -> tmpb      7   X0    POSTIDIV  ",
    "16E: SIGMA -> XA        4   none  NX        ",
    "16F: tmpa  -> DE        4   none  RNI       ",
    "170: Q     -> tmpc                          ",
    "171: X     -> tmpb      7   UNC   CORX      ",
    "172: A     -> tmpb      1   ADD   tmpc      ",
    "173: ZERO  -> X         5   UNC   AAEND     ",
    "174: Q     -> tmpb                          ",
    "175: ZERO  -> tmpa                          ",
    "176: A     -> tmpc      7   UNC   CORD      ",
    "177:                    1   COM1  tmpc      ",
    "178: SIGMA -> X         1   PASS  tmpa, NX  ",
    "179: SIGMA -> A         4   none  RNI      F",
    "17A:",
    "17B:",
    "17C: M     -> tmpb      1   XI    tmpb, NX  ",
    "17D: SIGMA -> M         4   none  RNI      F",
    "17E:                                        ",
    "17F: ZERO  -> tmpa      1   RRCY  tmpc      ",
    "180: SIGMA -> tmpc      4   MAXC  none      ",
    "181:                    0   NCY      8      ",
    "182:                    1   ADD   tmpa      ",
    "183: SIGMA -> tmpa                         F",
    "184:                    1   RRCY  tmpa      ",
    "185: SIGMA -> tmpa      1   RRCY  tmpc      ",
    "186: SIGMA -> tmpc      0   NCZ      5      ",
    "187:                    4   none  RTN       ",
    "188:                    1   SUBT  tmpa      ",
    "189: SIGMA -> no dest   4   MAXC  none     F",
    "18A:                    5   NCY   INT0      ",
    "18B:                    1   LRCY  tmpc      ",
    "18C: SIGMA -> tmpc      1   LRCY  tmpa      ",
    "18D: SIGMA -> tmpa      1   SUBT  tmpa      ",
    "18E:                    0   CY      13      ",
    "18F: SIGMA -> no dest                      F",
    "190:                    0   NCY     14      ",
    "191:                    0   NCZ      3      ",
    "192:                    1   LRCY  tmpc      ",
    "193: SIGMA -> tmpc                          ",
    "194: SIGMA -> no dest   4   none  RTN       ",
    "195:                    4   RCY   none      ",
    "196: SIGMA -> tmpa      0   NCZ      3      ",
    "197:                    0   UNC     10      ",
    "198: CR    -> tmpbL     0   UNC      6      ",
    "199: CR    -> tmpbL     0   UNC      6      ",
    "19A: XA    -> tmpc      6   IRQ   D0,P0     ",
    "19B: OPR   -> XA        4   none  SUSP      ",
    "19C: X     -> tmpbL                         ",
    "19D: tmpc  -> XA                            ",
    "19E: ZERO  -> tmpbH     1   ADD   tmpb      ",
    "19F: SIGMA -> tmpb                          ",
    "1A0: SIGMA -> IND       6   R     D0,P2     ",
    "1A1: OPR   -> tmpb      1   DEC2  tmpc      ",
    "1A2: SP    -> tmpc      6   R     D0,P0     ",
    "1A3: OPR   -> tmpa      4   none  SUSP      ",
    "1A4: F     -> OPR       4   CITF  none      ",
    "1A5: SIGMA -> IND       6   w     DS,P0     ",
    "1A6: IND   -> tmpc      5   UNC   FARCALL2  ",
    "1A7: CR    -> tmpbL     0   UNC      6      ",
    "1A8: Q     -> tmpbL     5   UNC   INTR      ",
    "1A9: tmpb  -> OPR       5   UNC   INTR      ",
    "1AA:",
    "1AB:",
    "1AC:                                        ",
    "1AD:                    0   OF       3      ",
    "1AE:                    4   none  RNI       ",
    "1AF: CR    -> tmpbL     5   UNC   INTR      ",
    "1B0:                    0   UNC      2      ",
    "1B1:                                        ",
    "1B2: CR    -> tmpbL     5   UNC   INTR      ",
    "1B3:",
    "1B4: SIGMA -> no dest                       ",
    "1B5:                    0   NCY      7      ",
    "1B6:                    1   NEG   tmpc      ",
    "1B7: SIGMA -> tmpc      1   COM1  tmpa     F",
    "1B8:                    0   CY       6      ",
    "1B9:                    1   NEG   tmpa      ",
    "1BA: SIGMA -> tmpa      4   CF1   none      ",
    "1BB:                    1   LRCY  tmpb      ",
    "1BC: SIGMA -> no dest   1   NEG   tmpb      ",
    "1BD:                    0   NCY     11      ",
    "1BE: SIGMA -> tmpb      4   CF1   RTN       ",
    "1BF:                    4   none  RTN       ",
    "1C0: SIGMA -> no dest   1   NEG   tmpc      ",
    "1C1:                    0   NCY      7      ",
    "1C2: SIGMA -> tmpc      4   CF1   none      ",
    "1C3:                    0   UNC      7      ",
    "1C4:                    5   NCY   INT0      ",
    "1C5:                    1   LRCY  tmpb      ",
    "1C6: SIGMA -> no dest   1   NEG   tmpa      ",
    "1C7:                    0   NCY      5      ",
    "1C8: SIGMA -> tmpa                          ",
    "1C9:                    1   INC   tmpc      ",
    "1CA:                    0   F1       8      ",
    "1CB:                    1   COM1  tmpc      ",
    "1CC:                    4   CCOF  RTN       ",
    "1CD: ZERO  -> tmpb      1   LRCY  tmpc      ",
    "1CE: SIGMA -> no dest   1   ADC   tmpa      ",
    "1CF: SIGMA -> no dest                      F",
    "1D0:                    0   Z        8      ",
    "1D1:                    4   SCOF  RTN       ",
    "1D2:                    1   PASS  tmpa      ",
    "1D3: SIGMA -> no dest   0   UNC     12     F",
    "1D4: HL    -> tmpa                          ",
    "1D5: IJ    -> tmpb                          ",
    "1D6: SIGMA -> tmpa      5   UNC   EAOFFSET  ",
    "1D7: MP    -> tmpa                          ",
    "1D8: IK    -> tmpb                          ",
    "1D9: SIGMA -> tmpa      5   UNC   EAOFFSET  ",
    "1DA: HL    -> tmpa      0   UNC      4      ",
    "1DB: MP    -> tmpa      0   UNC      1      ",
    "1DC: Q     -> tmpaL                         ",
    "1DD: Q     -> tmpaH     5   UNC   EAFINISH  ",
    "1DE: Q     -> tmpbL     0   MOD1    12      ",
    "1DF: Q     -> tmpbH                         ",
    "1E0: SIGMA -> tmpa      5   UNC   EAFINISH  ",
    "1E1: tmpa  -> IND       6   R     DD,P0     ",
    "1E2: OPR   -> tmpb      4   none  RTN       ",
    "1E3: tmpa  -> IND       4   none  RTN       ",
    "1E4: ZERO  -> RD        4   none  SUSP      ",
    "1E5: ONES  -> RC                            ",
    "1E6: ZERO  -> PC        4   FLUSH none      ",
    "1E7: ZERO  -> F                             ",
    "1E8: ZERO  -> RA                            ",
    "1E9: ZERO  -> RS        4   none  RNI       ",
    "1EA:",
    "1EB:",
    "1EC: SIGMA -> PC        4   FLUSH RNI       ",
    "1ED:",
    "1EE:",
    "1EF:",
    "1F0: tmpc  -> BC        0   NZ       1      ",
    "1F1:                    4   none  RNI       ",
    "1F2:",
    "1F3:",
    "1F4:                    4   none  RNI       ",
    "1F5:",
    "1F6:",
    "1F7:",
    "1F8: OPR   -> M         0   F1       5      ",
    "1F9:                    4   none  RNI       ",
    "1FA: IND   -> tmpaL     1   LRCY  tmpc     F",
    "1FB:",
    "1FC:                    4   none  RNI       ",
    "1FD:",
    "1FE: A     -> tmpa      5   INT   FARCALL2  ",
    "1FF: B     -> E         5   UNC   INTR     F",
};

const uint32_t GeneratedCpu::interruptGroup = 0x3fcf;

const GeneratedCpu::InstructionEntry GeneratedCpu::mc_instruction_table[256] = {
    {0x235ff, false, false, {0x0000,0x0000,0x0000,0x0000,0x0000,0x0000,0x0000,0x0000,}}, // 00
    {0x235ff, true, false, {0x0010,0x0010,0x0010,0x0010,0x0010,0x0010,0x0010,0x0010,}}, // 01
    {0x235ff, false, false, {0x0020,0x0020,0x0020,0x0020,0x0020,0x0020,0x0020,0x0020,}}, // 02
    {0x235ff, true, false, {0x0030,0x0030,0x0030,0x0030,0x0030,0x0030,0x0030,0x0030,}}, // 03
    {0x376d, false, false, {0x0040,0x0040,0x0040,0x0040,0x0040,0x0040,0x0040,0x0040,}}, // 04
    {0x376d, true, false, {0x0050,0x0050,0x0050,0x0050,0x0050,0x0050,0x0050,0x0050,}}, // 05
    {0x3fcd, true, false, {0x0060,0x0060,0x0060,0x0060,0x0060,0x0060,0x0060,0x0060,}}, // 06
    {0x1003fcd, true, false, {0x0070,0x0070,0x0070,0x0070,0x0070,0x0070,0x0070,0x0070,}}, // 07
    {0x235ff, false, false, {0x0080,0x0080,0x0080,0x0080,0x0080,0x0080,0x0080,0x0080,}}, // 08
    {0x235ff, true, false, {0x0090,0x0090,0x0090,0x0090,0x0090,0x0090,0x0090,0x0090,}}, // 09
    {0x235ff, false, false, {0x00a0,0x00a0,0x00a0,0x00a0,0x00a0,0x00a0,0x00a0,0x00a0,}}, // 0a
    {0x235ff, true, false, {0x00b0,0x00b0,0x00b0,0x00b0,0x00b0,0x00b0,0x00b0,0x00b0,}}, // 0b
    {0x376d, false, false, {0x00c0,0x00c0,0x00c0,0x00c0,0x00c0,0x00c0,0x00c0,0x00c0,}}, // 0c
    {0x376d, true, false, {0x00d0,0x00d0,0x00d0,0x00d0,0x00d0,0x00d0,0x00d0,0x00d0,}}, // 0d
    {0x3fcd, true, false, {0x00e0,0x00e0,0x00e0,0x00e0,0x00e0,0x00e0,0x00e0,0x00e0,}}, // 0e
    {0x1003fcd, true, false, {0x00f0,0x00f0,0x00f0,0x00f0,0x00f0,0x00f0,0x00f0,0x00f0,}}, // 0f
    {0x235ff, false, false, {0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,}}, // 10
    {0x235ff, true, false, {0x0110,0x0110,0x0110,0x0110,0x0110,0x0110,0x0110,0x0110,}}, // 11
    {0x235ff, false, false, {0x0120,0x0120,0x0120,0x0120,0x0120,0x0120,0x0120,0x0120,}}, // 12
    {0x235ff, true, false, {0x0130,0x0130,0x0130,0x0130,0x0130,0x0130,0x0130,0x0130,}}, // 13
    {0x376d, false, false, {0x0140,0x0140,0x0140,0x0140,0x0140,0x0140,0x0140,0x0140,}}, // 14
    {0x376d, true, false, {0x0150,0x0150,0x0150,0x0150,0x0150,0x0150,0x0150,0x0150,}}, // 15
    {0x3fcd, true, false, {0x0160,0x0160,0x0160,0x0160,0x0160,0x0160,0x0160,0x0160,}}, // 16
    {0x1003fcd, true, false, {0x0170,0x0170,0x0170,0x0170,0x0170,0x0170,0x0170,0x0170,}}, // 17
    {0x235ff, false, false, {0x0180,0x0180,0x0180,0x0180,0x0180,0x0180,0x0180,0x0180,}}, // 18
    {0x235ff, true, false, {0x0190,0x0190,0x0190,0x0190,0x0190,0x0190,0x0190,0x0190,}}, // 19
    {0x235ff, false, false, {0x01a0,0x01a0,0x01a0,0x01a0,0x01a0,0x01a0,0x01a0,0x01a0,}}, // 1a
    {0x235ff, true, false, {0x01b0,0x01b0,0x01b0,0x01b0,0x01b0,0x01b0,0x01b0,0x01b0,}}, // 1b
    {0x376d, false, false, {0x01c0,0x01c0,0x01c0,0x01c0,0x01c0,0x01c0,0x01c0,0x01c0,}}, // 1c
    {0x376d, true, false, {0x01d0,0x01d0,0x01d0,0x01d0,0x01d0,0x01d0,0x01d0,0x01d0,}}, // 1d
    {0x3fcd, true, false, {0x01e0,0x01e0,0x01e0,0x01e0,0x01e0,0x01e0,0x01e0,0x01e0,}}, // 1e
    {0x1003fcd, true, false, {0x01f0,0x01f0,0x01f0,0x01f0,0x01f0,0x01f0,0x01f0,0x01f0,}}, // 1f
    {0x235ff, false, false, {0x0200,0x0200,0x0200,0x0200,0x0200,0x0200,0x0200,0x0200,}}, // 20
    {0x235ff, true, false, {0x0210,0x0210,0x0210,0x0210,0x0210,0x0210,0x0210,0x0210,}}, // 21
    {0x235ff, false, false, {0x0220,0x0220,0x0220,0x0220,0x0220,0x0220,0x0220,0x0220,}}, // 22
    {0x235ff, true, false, {0x0230,0x0230,0x0230,0x0230,0x0230,0x0230,0x0230,0x0230,}}, // 23
    {0x376d, false, false, {0x0240,0x0240,0x0240,0x0240,0x0240,0x0240,0x0240,0x0240,}}, // 24
    {0x376d, true, false, {0x0250,0x0250,0x0250,0x0250,0x0250,0x0250,0x0250,0x0250,}}, // 25
    {0x203bc5, true, false, {0x0260,0x0260,0x0260,0x0260,0x0260,0x0260,0x0260,0x0260,}}, // 26
    {0x2fcd, false, false, {0x0270,0x0270,0x0270,0x0270,0x0270,0x0270,0x0270,0x0270,}}, // 27
    {0x235ff, false, false, {0x0280,0x0280,0x0280,0x0280,0x0280,0x0280,0x0280,0x0280,}}, // 28
    {0x235ff, true, false, {0x0290,0x0290,0x0290,0x0290,0x0290,0x0290,0x0290,0x0290,}}, // 29
    {0x235ff, false, false, {0x02a0,0x02a0,0x02a0,0x02a0,0x02a0,0x02a0,0x02a0,0x02a0,}}, // 2a
    {0x235ff, true, false, {0x02b0,0x02b0,0x02b0,0x02b0,0x02b0,0x02b0,0x02b0,0x02b0,}}, // 2b
    {0x376d, false, false, {0x02c0,0x02c0,0x02c0,0x02c0,0x02c0,0x02c0,0x02c0,0x02c0,}}, // 2c
    {0x376d, true, false, {0x02d0,0x02d0,0x02d0,0x02d0,0x02d0,0x02d0,0x02d0,0x02d0,}}, // 2d
    {0x203bc5, true, false, {0x02e0,0x02e0,0x02e0,0x02e0,0x02e0,0x02e0,0x02e0,0x02e0,}}, // 2e
    {0x2fcd, false, false, {0x02f0,0x02f0,0x02f0,0x02f0,0x02f0,0x02f0,0x02f0,0x02f0,}}, // 2f
    {0x235ff, false, false, {0x0300,0x0300,0x0300,0x0300,0x0300,0x0300,0x0300,0x0300,}}, // 30
    {0x235ff, true, false, {0x0310,0x0310,0x0310,0x0310,0x0310,0x0310,0x0310,0x0310,}}, // 31
    {0x235ff, false, false, {0x0320,0x0320,0x0320,0x0320,0x0320,0x0320,0x0320,0x0320,}}, // 32
    {0x235ff, true, false, {0x0330,0x0330,0x0330,0x0330,0x0330,0x0330,0x0330,0x0330,}}, // 33
    {0x376d, false, false, {0x0340,0x0340,0x0340,0x0340,0x0340,0x0340,0x0340,0x0340,}}, // 34
    {0x376d, true, false, {0x0350,0x0350,0x0350,0x0350,0x0350,0x0350,0x0350,0x0350,}}, // 35
    {0x203bc5, true, false, {0x0360,0x0360,0x0360,0x0360,0x0360,0x0360,0x0360,0x0360,}}, // 36
    {0x2fcd, false, false, {0x0370,0x0370,0x0370,0x0370,0x0370,0x0370,0x0370,0x0370,}}, // 37
    {0x235ff, false, false, {0x0380,0x0380,0x0380,0x0380,0x0380,0x0380,0x0380,0x0380,}}, // 38
    {0x235ff, true, false, {0x0390,0x0390,0x0390,0x0390,0x0390,0x0390,0x0390,0x0390,}}, // 39
    {0x235ff, false, false, {0x03a0,0x03a0,0x03a0,0x03a0,0x03a0,0x03a0,0x03a0,0x03a0,}}, // 3a
    {0x235ff, true, false, {0x03b0,0x03b0,0x03b0,0x03b0,0x03b0,0x03b0,0x03b0,0x03b0,}}, // 3b
    {0x376d, false, false, {0x03c0,0x03c0,0x03c0,0x03c0,0x03c0,0x03c0,0x03c0,0x03c0,}}, // 3c
    {0x376d, true, false, {0x03d0,0x03d0,0x03d0,0x03d0,0x03d0,0x03d0,0x03d0,0x03d0,}}, // 3d
    {0x203bc5, true, false, {0x03e0,0x03e0,0x03e0,0x03e0,0x03e0,0x03e0,0x03e0,0x03e0,}}, // 3e
    {0x2fcd, false, false, {0x03f0,0x03f0,0x03f0,0x03f0,0x03f0,0x03f0,0x03f0,0x03f0,}}, // 3f
    {0x7fcd, true, false, {0x0400,0x0400,0x0400,0x0400,0x0400,0x0400,0x0400,0x0400,}}, // 40
    {0x7fcd, true, false, {0x0410,0x0410,0x0410,0x0410,0x0410,0x0410,0x0410,0x0410,}}, // 41
    {0x7fcd, true, false, {0x0420,0x0420,0x0420,0x0420,0x0420,0x0420,0x0420,0x0420,}}, // 42
    {0x7fcd, true, false, {0x0430,0x0430,0x0430,0x0430,0x0430,0x0430,0x0430,0x0430,}}, // 43
    {0x7fcd, true, false, {0x0440,0x0440,0x0440,0x0440,0x0440,0x0440,0x0440,0x0440,}}, // 44
    {0x7fcd, true, false, {0x0450,0x0450,0x0450,0x0450,0x0450,0x0450,0x0450,0x0450,}}, // 45
    {0x7fcd, true, false, {0x0460,0x0460,0x0460,0x0460,0x0460,0x0460,0x0460,0x0460,}}, // 46
    {0x7fcd, true, false, {0x0470,0x0470,0x0470,0x0470,0x0470,0x0470,0x0470,0x0470,}}, // 47
    {0x7fcd, true, false, {0x0480,0x0480,0x0480,0x0480,0x0480,0x0480,0x0480,0x0480,}}, // 48
    {0x7fcd, true, false, {0x0490,0x0490,0x0490,0x0490,0x0490,0x0490,0x0490,0x0490,}}, // 49
    {0x7fcd, true, false, {0x04a0,0x04a0,0x04a0,0x04a0,0x04a0,0x04a0,0x04a0,0x04a0,}}, // 4a
    {0x7fcd, true, false, {0x04b0,0x04b0,0x04b0,0x04b0,0x04b0,0x04b0,0x04b0,0x04b0,}}, // 4b
    {0x7fcd, true, false, {0x04c0,0x04c0,0x04c0,0x04c0,0x04c0,0x04c0,0x04c0,0x04c0,}}, // 4c
    {0x7fcd, true, false, {0x04d0,0x04d0,0x04d0,0x04d0,0x04d0,0x04d0,0x04d0,0x04d0,}}, // 4d
    {0x7fcd, true, false, {0x04e0,0x04e0,0x04e0,0x04e0,0x04e0,0x04e0,0x04e0,0x04e0,}}, // 4e
    {0x7fcd, true, false, {0x04f0,0x04f0,0x04f0,0x04f0,0x04f0,0x04f0,0x04f0,0x04f0,}}, // 4f
    {0x7fcd, true, false, {0x0500,0x0500,0x0500,0x0500,0x0500,0x0500,0x0500,0x0500,}}, // 50
    {0x7fcd, true, false, {0x0510,0x0510,0x0510,0x0510,0x0510,0x0510,0x0510,0x0510,}}, // 51
    {0x7fcd, true, false, {0x0520,0x0520,0x0520,0x0520,0x0520,0x0520,0x0520,0x0520,}}, // 52
    {0x7fcd, true, false, {0x0530,0x0530,0x0530,0x0530,0x0530,0x0530,0x0530,0x0530,}}, // 53
    {0x7fcd, true, false, {0x0540,0x0540,0x0540,0x0540,0x0540,0x0540,0x0540,0x0540,}}, // 54
    {0x7fcd, true, false, {0x0550,0x0550,0x0550,0x0550,0x0550,0x0550,0x0550,0x0550,}}, // 55
    {0x7fcd, true, false, {0x0560,0x0560,0x0560,0x0560,0x0560,0x0560,0x0560,0x0560,}}, // 56
    {0x7fcd, true, false, {0x0570,0x0570,0x0570,0x0570,0x0570,0x0570,0x0570,0x0570,}}, // 57
    {0x7fcd, true, false, {0x0580,0x0580,0x0580,0x0580,0x0580,0x0580,0x0580,0x0580,}}, // 58
    {0x7fcd, true, false, {0x0590,0x0590,0x0590,0x0590,0x0590,0x0590,0x0590,0x0590,}}, // 59
    {0x7fcd, true, false, {0x05a0,0x05a0,0x05a0,0x05a0,0x05a0,0x05a0,0x05a0,0x05a0,}}, // 5a
    {0x7fcd, true, false, {0x05b0,0x05b0,0x05b0,0x05b0,0x05b0,0x05b0,0x05b0,0x05b0,}}, // 5b
    {0x7fcd, true, false, {0x05c0,0x05c0,0x05c0,0x05c0,0x05c0,0x05c0,0x05c0,0x05c0,}}, // 5c
    {0x7fcd, true, false, {0x05d0,0x05d0,0x05d0,0x05d0,0x05d0,0x05d0,0x05d0,0x05d0,}}, // 5d
    {0x7fcd, true, false, {0x05e0,0x05e0,0x05e0,0x05e0,0x05e0,0x05e0,0x05e0,0x05e0,}}, // 5e
    {0x7fcd, true, false, {0x05f0,0x05f0,0x05f0,0x05f0,0x05f0,0x05f0,0x05f0,0x05f0,}}, // 5f
    {0x7fcd, true, false, {0x0600,0x0600,0x0600,0x0600,0x0600,0x0600,0x0600,0x0600,}}, // 60
    {0x7fcd, true, false, {0x0610,0x0610,0x0610,0x0610,0x0610,0x0610,0x0610,0x0610,}}, // 61
    {0x7fcd, true, false, {0x0620,0x0620,0x0620,0x0620,0x0620,0x0620,0x0620,0x0620,}}, // 62
    {0x7fcd, true, false, {0x0630,0x0630,0x0630,0x0630,0x0630,0x0630,0x0630,0x0630,}}, // 63
    {0x7fcd, true, false, {0x0640,0x0640,0x0640,0x0640,0x0640,0x0640,0x0640,0x0640,}}, // 64
    {0x7fcd, true, false, {0x0650,0x0650,0x0650,0x0650,0x0650,0x0650,0x0650,0x0650,}}, // 65
    {0x7fcd, true, false, {0x0660,0x0660,0x0660,0x0660,0x0660,0x0660,0x0660,0x0660,}}, // 66
    {0x7fcd, true, false, {0x0670,0x0670,0x0670,0x0670,0x0670,0x0670,0x0670,0x0670,}}, // 67
    {0x7fcd, true, false, {0x0680,0x0680,0x0680,0x0680,0x0680,0x0680,0x0680,0x0680,}}, // 68
    {0x7fcd, true, false, {0x0690,0x0690,0x0690,0x0690,0x0690,0x0690,0x0690,0x0690,}}, // 69
    {0x7fcd, true, false, {0x06a0,0x06a0,0x06a0,0x06a0,0x06a0,0x06a0,0x06a0,0x06a0,}}, // 6a
    {0x7fcd, true, false, {0x06b0,0x06b0,0x06b0,0x06b0,0x06b0,0x06b0,0x06b0,0x06b0,}}, // 6b
    {0x7fcd, true, false, {0x06c0,0x06c0,0x06c0,0x06c0,0x06c0,0x06c0,0x06c0,0x06c0,}}, // 6c
    {0x7fcd, true, false, {0x06d0,0x06d0,0x06d0,0x06d0,0x06d0,0x06d0,0x06d0,0x06d0,}}, // 6d
    {0x7fcd, true, false, {0x06e0,0x06e0,0x06e0,0x06e0,0x06e0,0x06e0,0x06e0,0x06e0,}}, // 6e
    {0x7fcd, true, false, {0x06f0,0x06f0,0x06f0,0x06f0,0x06f0,0x06f0,0x06f0,0x06f0,}}, // 6f
    {0x7fcd, true, false, {0x0700,0x0700,0x0700,0x0700,0x0700,0x0700,0x0700,0x0700,}}, // 70
    {0x7fcd, true, false, {0x0710,0x0710,0x0710,0x0710,0x0710,0x0710,0x0710,0x0710,}}, // 71
    {0x7fcd, true, false, {0x0720,0x0720,0x0720,0x0720,0x0720,0x0720,0x0720,0x0720,}}, // 72
    {0x7fcd, true, false, {0x0730,0x0730,0x0730,0x0730,0x0730,0x0730,0x0730,0x0730,}}, // 73
    {0x7fcd, true, false, {0x0740,0x0740,0x0740,0x0740,0x0740,0x0740,0x0740,0x0740,}}, // 74
    {0x7fcd, true, false, {0x0750,0x0750,0x0750,0x0750,0x0750,0x0750,0x0750,0x0750,}}, // 75
    {0x7fcd, true, false, {0x0760,0x0760,0x0760,0x0760,0x0760,0x0760,0x0760,0x0760,}}, // 76
    {0x7fcd, true, false, {0x0770,0x0770,0x0770,0x0770,0x0770,0x0770,0x0770,0x0770,}}, // 77
    {0x7fcd, true, false, {0x0780,0x0780,0x0780,0x0780,0x0780,0x0780,0x0780,0x0780,}}, // 78
    {0x7fcd, true, false, {0x0790,0x0790,0x0790,0x0790,0x0790,0x0790,0x0790,0x0790,}}, // 79
    {0x7fcd, true, false, {0x07a0,0x07a0,0x07a0,0x07a0,0x07a0,0x07a0,0x07a0,0x07a0,}}, // 7a
    {0x7fcd, true, false, {0x07b0,0x07b0,0x07b0,0x07b0,0x07b0,0x07b0,0x07b0,0x07b0,}}, // 7b
    {0x7fcd, true, false, {0x07c0,0x07c0,0x07c0,0x07c0,0x07c0,0x07c0,0x07c0,0x07c0,}}, // 7c
    {0x7fcd, true, false, {0x07d0,0x07d0,0x07d0,0x07d0,0x07d0,0x07d0,0x07d0,0x07d0,}}, // 7d
    {0x7fcd, true, false, {0x07e0,0x07e0,0x07e0,0x07e0,0x07e0,0x07e0,0x07e0,0x07e0,}}, // 7e
    {0x7fcd, true, false, {0x07f0,0x07f0,0x07f0,0x07f0,0x07f0,0x07f0,0x07f0,0x07f0,}}, // 7f
    {0x17ff, false, false, {0x0800,0x0800,0x0800,0x0800,0x0800,0x0800,0x0800,0x0800,}}, // 80
    {0x17ff, true, false, {0x0810,0x0810,0x0810,0x0810,0x0810,0x0810,0x0810,0x0810,}}, // 81
    {0x17ff, false, false, {0x0820,0x0820,0x0820,0x0820,0x0820,0x0820,0x0820,0x0820,}}, // 82
    {0x17ff, true, false, {0x0830,0x0830,0x0830,0x0830,0x0830,0x0830,0x0830,0x0830,}}, // 83
    {0x17ff, false, false, {0x0840,0x0840,0x0840,0x0840,0x0840,0x0840,0x0840,0x0840,}}, // 84
    {0x17ff, true, false, {0x0850,0x0850,0x0850,0x0850,0x0850,0x0850,0x0850,0x0850,}}, // 85
    {0x17ff, false, false, {0x0860,0x0860,0x0860,0x0860,0x0860,0x0860,0x0860,0x0860,}}, // 86
    {0x17ff, true, false, {0x0870,0x0870,0x0870,0x0870,0x0870,0x0870,0x0870,0x0870,}}, // 87
    {0x35dd, false, false, {0x0880,0x0880,0x0880,0x0880,0x0880,0x0880,0x0880,0x0880,}}, // 88
    {0x35dd, true, false, {0x0890,0x0890,0x0890,0x0890,0x0890,0x0890,0x0890,0x0890,}}, // 89
    {0x35df, false, false, {0x08a0,0x08a0,0x08a0,0x08a0,0x08a0,0x08a0,0x08a0,0x08a0,}}, // 8a
    {0x35df, true, false, {0x08b0,0x08b0,0x08b0,0x08b0,0x08b0,0x08b0,0x08b0,0x08b0,}}, // 8b
    {0x3cdd, true, false, {0x08c0,0x08c0,0x08c0,0x08c0,0x08c0,0x08c0,0x08c0,0x08c0,}}, // 8c
    {0x3fdd, true, false, {0x08d0,0x08d0,0x08d0,0x08d0,0x08d0,0x08d0,0x08d0,0x08d0,}}, // 8d
    {0x1003cdf, true, false, {0x08e0,0x08e0,0x08e0,0x08e0,0x08e0,0x08e0,0x08e0,0x08e0,}}, // 8e
    {0x3fdd, true, false, {0x08f0,0x08f0,0x08f0,0x08f0,0x08f0,0x08f0,0x08f0,0x08f0,}}, // 8f
    {0x3fcd, true, false, {0x0900,0x0900,0x0900,0x0900,0x0900,0x0900,0x0900,0x0900,}}, // 90
    {0x3fcd, true, false, {0x0910,0x0910,0x0910,0x0910,0x0910,0x0910,0x0910,0x0910,}}, // 91
    {0x3fcd, true, false, {0x0920,0x0920,0x0920,0x0920,0x0920,0x0920,0x0920,0x0920,}}, // 92
    {0x3fcd, true, false, {0x0930,0x0930,0x0930,0x0930,0x0930,0x0930,0x0930,0x0930,}}, // 93
    {0x3fcd, true, false, {0x0940,0x0940,0x0940,0x0940,0x0940,0x0940,0x0940,0x0940,}}, // 94
    {0x3fcd, true, false, {0x0950,0x0950,0x0950,0x0950,0x0950,0x0950,0x0950,0x0950,}}, // 95
    {0x3fcd, true, false, {0x0960,0x0960,0x0960,0x0960,0x0960,0x0960,0x0960,0x0960,}}, // 96
    {0x3fcd, true, false, {0x0970,0x0970,0x0970,0x0970,0x0970,0x0970,0x0970,0x0970,}}, // 97
    {0x3fcd, true, false, {0x0980,0x0980,0x0980,0x0980,0x0980,0x0980,0x0980,0x0980,}}, // 98
    {0x3fcd, true, false, {0x0990,0x0990,0x0990,0x0990,0x0990,0x0990,0x0990,0x0990,}}, // 99
    {0x3fcd, true, false, {0x09a0,0x09a0,0x09a0,0x09a0,0x09a0,0x09a0,0x09a0,0x09a0,}}, // 9a
    {0x3fcd, true, false, {0x09b0,0x09b0,0x09b0,0x09b0,0x09b0,0x09b0,0x09b0,0x09b0,}}, // 9b
    {0x3fcd, true, false, {0x09c0,0x09c0,0x09c0,0x09c0,0x09c0,0x09c0,0x09c0,0x09c0,}}, // 9c
    {0x3fcd, true, false, {0x09d0,0x09d0,0x09d0,0x09d0,0x09d0,0x09d0,0x09d0,0x09d0,}}, // 9d
    {0x3fcd, true, false, {0x09e0,0x09e0,0x09e0,0x09e0,0x09e0,0x09e0,0x09e0,0x09e0,}}, // 9e
    {0x3fcd, true, false, {0x09f0,0x09f0,0x09f0,0x09f0,0x09f0,0x09f0,0x09f0,0x09f0,}}, // 9f
    {0x374d, false, false, {0x0a00,0x0a00,0x0a00,0x0a00,0x0a00,0x0a00,0x0a00,0x0a00,}}, // a0
    {0x374d, true, false, {0x0a10,0x0a10,0x0a10,0x0a10,0x0a10,0x0a10,0x0a10,0x0a10,}}, // a1
    {0x374d, false, false, {0x0a20,0x0a20,0x0a20,0x0a20,0x0a20,0x0a20,0x0a20,0x0a20,}}, // a2
    {0x374d, true, false, {0x0a30,0x0a30,0x0a30,0x0a30,0x0a30,0x0a30,0x0a30,0x0a30,}}, // a3
    {0x374d, false, false, {0x0a40,0x0a40,0x0a40,0x0a40,0x0a40,0x0a40,0x0a40,0x0a40,}}, // a4
    {0x374d, true, false, {0x0a50,0x0a50,0x0a50,0x0a50,0x0a50,0x0a50,0x0a50,0x0a50,}}, // a5
    {0x374d, false, false, {0x0a60,0x0a60,0x0a60,0x0a60,0x0a60,0x0a60,0x0a60,0x0a60,}}, // a6
    {0x374d, true, false, {0x0a70,0x0a70,0x0a70,0x0a70,0x0a70,0x0a70,0x0a70,0x0a70,}}, // a7
    {0x374d, false, false, {0x0a80,0x0a80,0x0a80,0x0a80,0x0a80,0x0a80,0x0a80,0x0a80,}}, // a8
    {0x374d, true, false, {0x0a90,0x0a90,0x0a90,0x0a90,0x0a90,0x0a90,0x0a90,0x0a90,}}, // a9
    {0x374d, false, false, {0x0aa0,0x0aa0,0x0aa0,0x0aa0,0x0aa0,0x0aa0,0x0aa0,0x0aa0,}}, // aa
    {0x374d, true, false, {0x0ab0,0x0ab0,0x0ab0,0x0ab0,0x0ab0,0x0ab0,0x0ab0,0x0ab0,}}, // ab
    {0x374d, false, false, {0x0ac0,0x0ac0,0x0ac0,0x0ac0,0x0ac0,0x0ac0,0x0ac0,0x0ac0,}}, // ac
    {0x374d, true, false, {0x0ad0,0x0ad0,0x0ad0,0x0ad0,0x0ad0,0x0ad0,0x0ad0,0x0ad0,}}, // ad
    {0x374d, false, false, {0x0ae0,0x0ae0,0x0ae0,0x0ae0,0x0ae0,0x0ae0,0x0ae0,0x0ae0,}}, // ae
    {0x374d, true, false, {0x0af0,0x0af0,0x0af0,0x0af0,0x0af0,0x0af0,0x0af0,0x0af0,}}, // af
    {0x13fcd, true, false, {0x0b00,0x0b00,0x0b00,0x0b00,0x0b00,0x0b00,0x0b00,0x0b00,}}, // b0
    {0x13fcd, true, false, {0x0b10,0x0b10,0x0b10,0x0b10,0x0b10,0x0b10,0x0b10,0x0b10,}}, // b1
    {0x13fcd, true, false, {0x0b20,0x0b20,0x0b20,0x0b20,0x0b20,0x0b20,0x0b20,0x0b20,}}, // b2
    {0x13fcd, true, false, {0x0b30,0x0b30,0x0b30,0x0b30,0x0b30,0x0b30,0x0b30,0x0b30,}}, // b3
    {0x13fcd, true, false, {0x0b40,0x0b40,0x0b40,0x0b40,0x0b40,0x0b40,0x0b40,0x0b40,}}, // b4
    {0x13fcd, true, false, {0x0b50,0x0b50,0x0b50,0x0b50,0x0b50,0x0b50,0x0b50,0x0b50,}}, // b5
    {0x13fcd, true, false, {0x0b60,0x0b60,0x0b60,0x0b60,0x0b60,0x0b60,0x0b60,0x0b60,}}, // b6
    {0x13fcd, true, false, {0x0b70,0x0b70,0x0b70,0x0b70,0x0b70,0x0b70,0x0b70,0x0b70,}}, // b7
    {0x13fcd, true, false, {0x0b80,0x0b80,0x0b80,0x0b80,0x0b80,0x0b80,0x0b80,0x0b80,}}, // b8
    {0x13fcd, true, false, {0x0b90,0x0b90,0x0b90,0x0b90,0x0b90,0x0b90,0x0b90,0x0b90,}}, // b9
    {0x13fcd, true, false, {0x0ba0,0x0ba0,0x0ba0,0x0ba0,0x0ba0,0x0ba0,0x0ba0,0x0ba0,}}, // ba
    {0x13fcd, true, false, {0x0bb0,0x0bb0,0x0bb0,0x0bb0,0x0bb0,0x0bb0,0x0bb0,0x0bb0,}}, // bb
    {0x13fcd, true, false, {0x0bc0,0x0bc0,0x0bc0,0x0bc0,0x0bc0,0x0bc0,0x0bc0,0x0bc0,}}, // bc
    {0x13fcd, true, false, {0x0bd0,0x0bd0,0x0bd0,0x0bd0,0x0bd0,0x0bd0,0x0bd0,0x0bd0,}}, // bd
    {0x13fcd, true, false, {0x0be0,0x0be0,0x0be0,0x0be0,0x0be0,0x0be0,0x0be0,0x0be0,}}, // be
    {0x13fcd, true, false, {0x0bf0,0x0bf0,0x0bf0,0x0bf0,0x0bf0,0x0bf0,0x0bf0,0x0bf0,}}, // bf
    {0x3fcf, true, false, {0x0c00,0x0c00,0x0c00,0x0c00,0x0c00,0x0c00,0x0c00,0x0c00,}}, // c0
    {0x3fcf, true, false, {0x0c10,0x0c10,0x0c10,0x0c10,0x0c10,0x0c10,0x0c10,0x0c10,}}, // c1
    {0x3fcf, true, false, {0x0c20,0x0c20,0x0c20,0x0c20,0x0c20,0x0c20,0x0c20,0x0c20,}}, // c2
    {0x3fcf, true, false, {0x0c30,0x0c30,0x0c30,0x0c30,0x0c30,0x0c30,0x0c30,0x0c30,}}, // c3
    {0x3fdf, true, false, {0x0c40,0x0c40,0x0c40,0x0c40,0x0c40,0x0c40,0x0c40,0x0c40,}}, // c4
    {0x3fdf, true, false, {0x0c50,0x0c50,0x0c50,0x0c50,0x0c50,0x0c50,0x0c50,0x0c50,}}, // c5
    {0x37dd, false, false, {0x0c60,0x0c60,0x0c60,0x0c60,0x0c60,0x0c60,0x0c60,0x0c60,}}, // c6
    {0x37dd, true, false, {0x0c70,0x0c70,0x0c70,0x0c70,0x0c70,0x0c70,0x0c70,0x0c70,}}, // c7
    {0x3fcf, true, false, {0x0c80,0x0c80,0x0c80,0x0c80,0x0c80,0x0c80,0x0c80,0x0c80,}}, // c8
    {0x3fcf, true, false, {0x0c90,0x0c90,0x0c90,0x0c90,0x0c90,0x0c90,0x0c90,0x0c90,}}, // c9
    {0x3fcf, true, false, {0x0ca0,0x0ca0,0x0ca0,0x0ca0,0x0ca0,0x0ca0,0x0ca0,0x0ca0,}}, // ca
    {0x3fcf, true, false, {0x0cb0,0x0cb0,0x0cb0,0x0cb0,0x0cb0,0x0cb0,0x0cb0,0x0cb0,}}, // cb
    {0x3fcf, true, false, {0x0cc0,0x0cc0,0x0cc0,0x0cc0,0x0cc0,0x0cc0,0x0cc0,0x0cc0,}}, // cc
    {0x3fcf, true, false, {0x0cd0,0x0cd0,0x0cd0,0x0cd0,0x0cd0,0x0cd0,0x0cd0,0x0cd0,}}, // cd
    {0x3fcf, true, false, {0x0ce0,0x0ce0,0x0ce0,0x0ce0,0x0ce0,0x0ce0,0x0ce0,0x0ce0,}}, // ce
    {0x3fcf, true, false, {0x0cf0,0x0cf0,0x0cf0,0x0cf0,0x0cf0,0x0cf0,0x0cf0,0x0cf0,}}, // cf
    {0x37ff, false, false, {0x0d00,0x0d00,0x0d00,0x0d00,0x0d00,0x0d00,0x0d00,0x0d00,}}, // d0
    {0x37ff, true, false, {0x0d10,0x0d10,0x0d10,0x0d10,0x0d10,0x0d10,0x0d10,0x0d10,}}, // d1
    {0x37ff, false, false, {0x0d20,0x0d20,0x0d20,0x0d20,0x0d20,0x0d20,0x0d20,0x0d20,}}, // d2
    {0x37ff, true, false, {0x0d30,0x0d30,0x0d30,0x0d30,0x0d30,0x0d30,0x0d30,0x0d30,}}, // d3
    {0x2fcf, false, false, {0x0d40,0x0d40,0x0d40,0x0d40,0x0d40,0x0d40,0x0d40,0x0d40,}}, // d4
    {0x2fcf, false, false, {0x0d50,0x0d50,0x0d50,0x0d50,0x0d50,0x0d50,0x0d50,0x0d50,}}, // d5
    {0x2fcf, false, false, {0x0d60,0x0d60,0x0d60,0x0d60,0x0d60,0x0d60,0x0d60,0x0d60,}}, // d6
    {0x2fcf, false, false, {0x0d70,0x0d70,0x0d70,0x0d70,0x0d70,0x0d70,0x0d70,0x0d70,}}, // d7
    {0x3fdf, true, false, {0x0d80,0x0d80,0x0d80,0x0d80,0x0d80,0x0d80,0x0d80,0x0d80,}}, // d8
    {0x3fdf, true, false, {0x0d90,0x0d90,0x0d90,0x0d90,0x0d90,0x0d90,0x0d90,0x0d90,}}, // d9
    {0x3fdf, true, false, {0x0da0,0x0da0,0x0da0,0x0da0,0x0da0,0x0da0,0x0da0,0x0da0,}}, // da
    {0x3fdf, true, false, {0x0db0,0x0db0,0x0db0,0x0db0,0x0db0,0x0db0,0x0db0,0x0db0,}}, // db
    {0x3fdf, true, false, {0x0dc0,0x0dc0,0x0dc0,0x0dc0,0x0dc0,0x0dc0,0x0dc0,0x0dc0,}}, // dc
    {0x3fdf, true, false, {0x0dd0,0x0dd0,0x0dd0,0x0dd0,0x0dd0,0x0dd0,0x0dd0,0x0dd0,}}, // dd
    {0x3fdf, true, false, {0x0de0,0x0de0,0x0de0,0x0de0,0x0de0,0x0de0,0x0de0,0x0de0,}}, // de
    {0x3fdf, true, false, {0x0df0,0x0df0,0x0df0,0x0df0,0x0df0,0x0df0,0x0df0,0x0df0,}}, // df
    {0x1fcf, true, false, {0x0e00,0x0e00,0x0e00,0x0e00,0x0e00,0x0e00,0x0e00,0x0e00,}}, // e0
    {0x1fcf, true, false, {0x0e10,0x0e10,0x0e10,0x0e10,0x0e10,0x0e10,0x0e10,0x0e10,}}, // e1
    {0x1fcf, true, false, {0x0e20,0x0e20,0x0e20,0x0e20,0x0e20,0x0e20,0x0e20,0x0e20,}}, // e2
    {0x1fcf, true, false, {0x0e30,0x0e30,0x0e30,0x0e30,0x0e30,0x0e30,0x0e30,0x0e30,}}, // e3
    {0x374c, false, false, {0x0e40,0x0e40,0x0e40,0x0e40,0x0e40,0x0e40,0x0e40,0x0e40,}}, // e4
    {0x374c, true, false, {0x0e50,0x0e50,0x0e50,0x0e50,0x0e50,0x0e50,0x0e50,0x0e50,}}, // e5
    {0x374c, false, false, {0x0e60,0x0e60,0x0e60,0x0e60,0x0e60,0x0e60,0x0e60,0x0e60,}}, // e6
    {0x374c, true, false, {0x0e70,0x0e70,0x0e70,0x0e70,0x0e70,0x0e70,0x0e70,0x0e70,}}, // e7
    {0x1fcf, true, false, {0x0e80,0x0e80,0x0e80,0x0e80,0x0e80,0x0e80,0x0e80,0x0e80,}}, // e8
    {0x1fcf, true, false, {0x0e90,0x0e90,0x0e90,0x0e90,0x0e90,0x0e90,0x0e90,0x0e90,}}, // e9
    {0x1fcf, true, false, {0x0ea0,0x0ea0,0x0ea0,0x0ea0,0x0ea0,0x0ea0,0x0ea0,0x0ea0,}}, // ea
    {0x1fcf, true, false, {0x0eb0,0x0eb0,0x0eb0,0x0eb0,0x0eb0,0x0eb0,0x0eb0,0x0eb0,}}, // eb
    {0x374c, false, false, {0x0ec0,0x0ec0,0x0ec0,0x0ec0,0x0ec0,0x0ec0,0x0ec0,0x0ec0,}}, // ec
    {0x374c, true, false, {0x0ed0,0x0ed0,0x0ed0,0x0ed0,0x0ed0,0x0ed0,0x0ed0,0x0ed0,}}, // ed
    {0x374c, false, false, {0x0ee0,0x0ee0,0x0ee0,0x0ee0,0x0ee0,0x0ee0,0x0ee0,0x0ee0,}}, // ee
    {0x374c, true, false, {0x0ef0,0x0ef0,0x0ef0,0x0ef0,0x0ef0,0x0ef0,0x0ef0,0x0ef0,}}, // ef
    {0x403bc5, true, false, {0x0f00,0x0f00,0x0f00,0x0f00,0x0f00,0x0f00,0x0f00,0x0f00,}}, // f0
    {0x403bc5, true, false, {0x0f10,0x0f10,0x0f10,0x0f10,0x0f10,0x0f10,0x0f10,0x0f10,}}, // f1
    {0x103bc5, true, false, {0x0f20,0x0f20,0x0f20,0x0f20,0x0f20,0x0f20,0x0f20,0x0f20,}}, // f2
    {0x103bc5, true, false, {0x0f30,0x0f30,0x0f30,0x0f30,0x0f30,0x0f30,0x0f30,0x0f30,}}, // f3
    {0x83bcd, true, false, {0x0f40,0x0f40,0x0f40,0x0f40,0x0f40,0x0f40,0x0f40,0x0f40,}}, // f4
    {0x43bcd, true, false, {0x0f50,0x0f50,0x0f50,0x0f50,0x0f50,0x0f50,0x0f50,0x0f50,}}, // f5
    {0x37db, false, true, {0x0f00,0x0f10,0x0f20,0x0f30,0x0f40,0x0f50,0x0f60,0x0f70,}}, // f6
    {0x37db, true, true, {0x1f00,0x1f10,0x1f20,0x1f30,0x1f40,0x1f50,0x1f60,0x1f70,}}, // f7
    {0x3b8d, true, false, {0x0f80,0x0f80,0x0f80,0x0f80,0x0f80,0x0f80,0x0f80,0x0f80,}}, // f8
    {0x3b8d, true, false, {0x0f90,0x0f90,0x0f90,0x0f90,0x0f90,0x0f90,0x0f90,0x0f90,}}, // f9
    {0x803b8d, true, false, {0x0fa0,0x0fa0,0x0fa0,0x0fa0,0x0fa0,0x0fa0,0x0fa0,0x0fa0,}}, // fa
    {0x3b8d, true, false, {0x0fb0,0x0fb0,0x0fb0,0x0fb0,0x0fb0,0x0fb0,0x0fb0,0x0fb0,}}, // fb
    {0x3b8d, true, false, {0x0fc0,0x0fc0,0x0fc0,0x0fc0,0x0fc0,0x0fc0,0x0fc0,0x0fc0,}}, // fc
    {0x3b8d, true, false, {0x0fd0,0x0fd0,0x0fd0,0x0fd0,0x0fd0,0x0fd0,0x0fd0,0x0fd0,}}, // fd
    {0x77db, false, true, {0x0f80,0x0f90,0x0fa0,0x0fb0,0x0fc0,0x0fd0,0x0fe0,0x0ff0,}}, // fe
    {0x77db, true, true, {0x1f80,0x1f90,0x1fa0,0x1fb0,0x1fc0,0x1fd0,0x1fe0,0x1ff0,}}, // ff
};

const GeneratedCpu::EffectiveAddressEntry GeneratedCpu::mc_ea_table[256] = {
    {0x1400, Segment::DS}, // 00
    {0x1406, Segment::DS}, // 01
    {0x1407, Segment::SS}, // 02
    {0x1403, Segment::SS}, // 03
    {0x08b3, Segment::DS}, // 04
    {0x0bf3, Segment::DS}, // 05
    {0x1408, Segment::DS}, // 06
    {0x05f3, Segment::DS}, // 07
    {0x1400, Segment::DS}, // 08
    {0x1406, Segment::DS}, // 09
    {0x1407, Segment::SS}, // 0a
    {0x1403, Segment::SS}, // 0b
    {0x08b3, Segment::DS}, // 0c
    {0x0bf3, Segment::DS}, // 0d
    {0x1408, Segment::DS}, // 0e
    {0x05f3, Segment::DS}, // 0f
    {0x1400, Segment::DS}, // 10
    {0x1406, Segment::DS}, // 11
    {0x1407, Segment::SS}, // 12
    {0x1403, Segment::SS}, // 13
    {0x08b3, Segment::DS}, // 14
    {0x0bf3, Segment::DS}, // 15
    {0x1408, Segment::DS}, // 16
    {0x05f3, Segment::DS}, // 17
    {0x1400, Segment::DS}, // 18
    {0x1406, Segment::DS}, // 19
    {0x1407, Segment::SS}, // 1a
    {0x1403, Segment::SS}, // 1b
    {0x08b3, Segment::DS}, // 1c
    {0x0bf3, Segment::DS}, // 1d
    {0x1408, Segment::DS}, // 1e
    {0x05f3, Segment::DS}, // 1f
    {0x1400, Segment::DS}, // 20
    {0x1406, Segment::DS}, // 21
    {0x1407, Segment::SS}, // 22
    {0x1403, Segment::SS}, // 23
    {0x08b3, Segment::DS}, // 24
    {0x0bf3, Segment::DS}, // 25
    {0x1408, Segment::DS}, // 26
    {0x05f3, Segment::DS}, // 27
    {0x1400, Segment::DS}, // 28
    {0x1406, Segment::DS}, // 29
    {0x1407, Segment::SS}, // 2a
    {0x1403, Segment::SS}, // 2b
    {0x08b3, Segment::DS}, // 2c
    {0x0bf3, Segment::DS}, // 2d
    {0x1408, Segment::DS}, // 2e
    {0x05f3, Segment::DS}, // 2f
    {0x1400, Segment::DS}, // 30
    {0x1406, Segment::DS}, // 31
    {0x1407, Segment::SS}, // 32
    {0x1403, Segment::SS}, // 33
    {0x08b3, Segment::DS}, // 34
    {0x0bf3, Segment::DS}, // 35
    {0x1408, Segment::DS}, // 36
    {0x05f3, Segment::DS}, // 37
    {0x1400, Segment::DS}, // 38
    {0x1406, Segment::DS}, // 39
    {0x1407, Segment::SS}, // 3a
    {0x1403, Segment::SS}, // 3b
    {0x08b3, Segment::DS}, // 3c
    {0x0bf3, Segment::DS}, // 3d
    {0x1408, Segment::DS}, // 3e
    {0x05f3, Segment::DS}, // 3f
    {0x1400, Segment::DS}, // 40
    {0x1406, Segment::DS}, // 41
    {0x1407, Segment::SS}, // 42
    {0x1403, Segment::SS}, // 43
    {0x08b3, Segment::DS}, // 44
    {0x0bf3, Segment::DS}, // 45
    {0x1f93, Segment::SS}, // 46
    {0x05f3, Segment::DS}, // 47
    {0x1400, Segment::DS}, // 48
    {0x1406, Segment::DS}, // 49
    {0x1407, Segment::SS}, // 4a
    {0x1403, Segment::SS}, // 4b
    {0x08b3, Segment::DS}, // 4c
    {0x0bf3, Segment::DS}, // 4d
    {0x1f93, Segment::SS}, // 4e
    {0x05f3, Segment::DS}, // 4f
    {0x1400, Segment::DS}, // 50
    {0x1406, Segment::DS}, // 51
    {0x1407, Segment::SS}, // 52
    {0x1403, Segment::SS}, // 53
    {0x08b3, Segment::DS}, // 54
    {0x0bf3, Segment::DS}, // 55
    {0x1f93, Segment::SS}, // 56
    {0x05f3, Segment::DS}, // 57
    {0x1400, Segment::DS}, // 58
    {0x1406, Segment::DS}, // 59
    {0x1407, Segment::SS}, // 5a
    {0x1403, Segment::SS}, // 5b
    {0x08b3, Segment::DS}, // 5c
    {0x0bf3, Segment::DS}, // 5d
    {0x1f93, Segment::SS}, // 5e
    {0x05f3, Segment::DS}, // 5f
    {0x1400, Segment::DS}, // 60
    {0x1406, Segment::DS}, // 61
    {0x1407, Segment::SS}, // 62
    {0x1403, Segment::SS}, // 63
    {0x08b3, Segment::DS}, // 64
    {0x0bf3, Segment::DS}, // 65
    {0x1f93, Segment::SS}, // 66
    {0x05f3, Segment::DS}, // 67
    {0x1400, Segment::DS}, // 68
    {0x1406, Segment::DS}, // 69
    {0x1407, Segment::SS}, // 6a
    {0x1403, Segment::SS}, // 6b
    {0x08b3, Segment::DS}, // 6c
    {0x0bf3, Segment::DS}, // 6d
    {0x1f93, Segment::SS}, // 6e
    {0x05f3, Segment::DS}, // 6f
    {0x1400, Segment::DS}, // 70
    {0x1406, Segment::DS}, // 71
    {0x1407, Segment::SS}, // 72
    {0x1403, Segment::SS}, // 73
    {0x08b3, Segment::DS}, // 74
    {0x0bf3, Segment::DS}, // 75
    {0x1f93, Segment::SS}, // 76
    {0x05f3, Segment::DS}, // 77
    {0x1400, Segment::DS}, // 78
    {0x1406, Segment::DS}, // 79
    {0x1407, Segment::SS}, // 7a
    {0x1403, Segment::SS}, // 7b
    {0x08b3, Segment::DS}, // 7c
    {0x0bf3, Segment::DS}, // 7d
    {0x1f93, Segment::SS}, // 7e
    {0x05f3, Segment::DS}, // 7f
    {0x1400, Segment::DS}, // 80
    {0x1406, Segment::DS}, // 81
    {0x1407, Segment::SS}, // 82
    {0x1403, Segment::SS}, // 83
    {0x08b3, Segment::DS}, // 84
    {0x0bf3, Segment::DS}, // 85
    {0x1f93, Segment::SS}, // 86
    {0x05f3, Segment::DS}, // 87
    {0x1400, Segment::DS}, // 88
    {0x1406, Segment::DS}, // 89
    {0x1407, Segment::SS}, // 8a
    {0x1403, Segment::SS}, // 8b
    {0x08b3, Segment::DS}, // 8c
    {0x0bf3, Segment::DS}, // 8d
    {0x1f93, Segment::SS}, // 8e
    {0x05f3, Segment::DS}, // 8f
    {0x1400, Segment::DS}, // 90
    {0x1406, Segment::DS}, // 91
    {0x1407, Segment::SS}, // 92
    {0x1403, Segment::SS}, // 93
    {0x08b3, Segment::DS}, // 94
    {0x0bf3, Segment::DS}, // 95
    {0x1f93, Segment::SS}, // 96
    {0x05f3, Segment::DS}, // 97
    {0x1400, Segment::DS}, // 98
    {0x1406, Segment::DS}, // 99
    {0x1407, Segment::SS}, // 9a
    {0x1403, Segment::SS}, // 9b
    {0x08b3, Segment::DS}, // 9c
    {0x0bf3, Segment::DS}, // 9d
    {0x1f93, Segment::SS}, // 9e
    {0x05f3, Segment::DS}, // 9f
    {0x1400, Segment::DS}, // a0
    {0x1406, Segment::DS}, // a1
    {0x1407, Segment::SS}, // a2
    {0x1403, Segment::SS}, // a3
    {0x08b3, Segment::DS}, // a4
    {0x0bf3, Segment::DS}, // a5
    {0x1f93, Segment::SS}, // a6
    {0x05f3, Segment::DS}, // a7
    {0x1400, Segment::DS}, // a8
    {0x1406, Segment::DS}, // a9
    {0x1407, Segment::SS}, // aa
    {0x1403, Segment::SS}, // ab
    {0x08b3, Segment::DS}, // ac
    {0x0bf3, Segment::DS}, // ad
    {0x1f93, Segment::SS}, // ae
    {0x05f3, Segment::DS}, // af
    {0x1400, Segment::DS}, // b0
    {0x1406, Segment::DS}, // b1
    {0x1407, Segment::SS}, // b2
    {0x1403, Segment::SS}, // b3
    {0x08b3, Segment::DS}, // b4
    {0x0bf3, Segment::DS}, // b5
    {0x1f93, Segment::SS}, // b6
    {0x05f3, Segment::DS}, // b7
    {0x1400, Segment::DS}, // b8
    {0x1406, Segment::DS}, // b9
    {0x1407, Segment::SS}, // ba
    {0x1403, Segment::SS}, // bb
    {0x08b3, Segment::DS}, // bc
    {0x0bf3, Segment::DS}, // bd
    {0x1f93, Segment::SS}, // be
    {0x05f3, Segment::DS}, // bf
    {0x1400, Segment::DS}, // c0
    {0x1406, Segment::DS}, // c1
    {0x1407, Segment::SS}, // c2
    {0x1403, Segment::SS}, // c3
    {0x08b3, Segment::DS}, // c4
    {0x0bf3, Segment::DS}, // c5
    {0x1fff, Segment::DS}, // c6
    {0x05f3, Segment::DS}, // c7
    {0x1400, Segment::DS}, // c8
    {0x1406, Segment::DS}, // c9
    {0x1407, Segment::SS}, // ca
    {0x1403, Segment::SS}, // cb
    {0x08b3, Segment::DS}, // cc
    {0x0bf3, Segment::DS}, // cd
    {0x1fff, Segment::DS}, // ce
    {0x05f3, Segment::DS}, // cf
    {0x1400, Segment::DS}, // d0
    {0x1406, Segment::DS}, // d1
    {0x1407, Segment::SS}, // d2
    {0x1403, Segment::SS}, // d3
    {0x08b3, Segment::DS}, // d4
    {0x0bf3, Segment::DS}, // d5
    {0x1fff, Segment::DS}, // d6
    {0x05f3, Segment::DS}, // d7
    {0x1400, Segment::DS}, // d8
    {0x1406, Segment::DS}, // d9
    {0x1407, Segment::SS}, // da
    {0x1403, Segment::SS}, // db
    {0x08b3, Segment::DS}, // dc
    {0x0bf3, Segment::DS}, // dd
    {0x1fff, Segment::DS}, // de
    {0x05f3, Segment::DS}, // df
    {0x1400, Segment::DS}, // e0
    {0x1406, Segment::DS}, // e1
    {0x1407, Segment::SS}, // e2
    {0x1403, Segment::SS}, // e3
    {0x08b3, Segment::DS}, // e4
    {0x0bf3, Segment::DS}, // e5
    {0x1fff, Segment::DS}, // e6
    {0x05f3, Segment::DS}, // e7
    {0x1400, Segment::DS}, // e8
    {0x1406, Segment::DS}, // e9
    {0x1407, Segment::SS}, // ea
    {0x1403, Segment::SS}, // eb
    {0x08b3, Segment::DS}, // ec
    {0x0bf3, Segment::DS}, // ed
    {0x1fff, Segment::DS}, // ee
    {0x05f3, Segment::DS}, // ef
    {0x1400, Segment::DS}, // f0
    {0x1406, Segment::DS}, // f1
    {0x1407, Segment::SS}, // f2
    {0x1403, Segment::SS}, // f3
    {0x08b3, Segment::DS}, // f4
    {0x0bf3, Segment::DS}, // f5
    {0x1fff, Segment::DS}, // f6
    {0x05f3, Segment::DS}, // f7
    {0x1400, Segment::DS}, // f8
    {0x1406, Segment::DS}, // f9
    {0x1407, Segment::SS}, // fa
    {0x1403, Segment::SS}, // fb
    {0x08b3, Segment::DS}, // fc
    {0x0bf3, Segment::DS}, // fd
    {0x1fff, Segment::DS}, // fe
    {0x05f3, Segment::DS}, // ff
};

const GeneratedCpu::Model GeneratedCpu::defaultModel = GeneratedCpu::Model::Intel8086;
const GeneratedCpu::MicrocodeId GeneratedCpu::mc_8088_dispatch_ids[512] = {
    56,
    57,
    58,
    59,
    60,
    invalidMethod,
    invalidMethod,
    invalidMethod,
    61,
    62,
    63,
    64,
    65,
    66,
    67,
    68,
    69,
    invalidMethod,
    invalidMethod,
    invalidMethod,
    70,
    71,
    72,
    73,
    74,
    75,
    76,
    77,
    78,
    79,
    80,
    81,
    82,
    83,
    84,
    85,
    0,
    86,
    87,
    88,
    1,
    89,
    90,
    91,
    2,
    92,
    93,
    94,
    3,
    95,
    96,
    97,
    98,
    99,
    100,
    101,
    102,
    103,
    104,
    invalidMethod,
    105,
    106,
    107,
    invalidMethod,
    108,
    109,
    110,
    111,
    112,
    113,
    invalidMethod,
    invalidMethod,
    invalidMethod,
    invalidMethod,
    invalidMethod,
    invalidMethod,
    114,
    115,
    116,
    invalidMethod,
    117,
    118,
    119,
    invalidMethod,
    120,
    121,
    invalidMethod,
    invalidMethod,
    4,
    122,
    123,
    124,
    125,
    126,
    127,
    invalidMethod,
    128,
    129,
    130,
    131,
    132,
    133,
    134,
    135,
    136,
    137,
    138,
    139,
    140,
    141,
    5,
    142,
    143,
    144,
    145,
    146,
    147,
    148,
    149,
    150,
    6,
    151,
    152,
    invalidMethod,
    153,
    154,
    155,
    156,
    157,
    158,
    159,
    160,
    161,
    162,
    163,
    invalidMethod,
    164,
    165,
    166,
    invalidMethod,
    7,
    167,
    168,
    169,
    8,
    170,
    171,
    172,
    173,
    174,
    175,
    invalidMethod,
    176,
    177,
    178,
    179,
    180,
    181,
    182,
    183,
    184,
    185,
    186,
    invalidMethod,
    9,
    187,
    188,
    189,
    190,
    invalidMethod,
    invalidMethod,
    invalidMethod,
    191,
    192,
    193,
    194,
    195,
    10,
    196,
    197,
    198,
    199,
    invalidMethod,
    invalidMethod,
    200,
    201,
    invalidMethod,
    invalidMethod,
    202,
    203,
    204,
    205,
    206,
    207,
    208,
    209,
    210,
    211,
    212,
    213,
    214,
    215,
    11,
    216,
    217,
    218,
    12,
    219,
    220,
    221,
    222,
    223,
    224,
    225,
    invalidMethod,
    invalidMethod,
    226,
    227,
    invalidMethod,
    invalidMethod,
    228,
    229,
    230,
    231,
    232,
    233,
    234,
    235,
    236,
    237,
    238,
    invalidMethod,
    239,
    240,
    241,
    invalidMethod,
    242,
    243,
    invalidMethod,
    invalidMethod,
    13,
    244,
    245,
    246,
    14,
    247,
    248,
    249,
    250,
    15,
    251,
    252,
    253,
    254,
    255,
    256,
    16,
    257,
    258,
    259,
    260,
    261,
    invalidMethod,
    invalidMethod,
    262,
    invalidMethod,
    invalidMethod,
    invalidMethod,
    17,
    263,
    264,
    265,
    266,
    267,
    18,
    268,
    269,
    270,
    271,
    272,
    273,
    274,
    275,
    276,
    277,
    278,
    279,
    280,
    281,
    282,
    283,
    19,
    284,
    285,
    20,
    286,
    287,
    288,
    289,
    290,
    291,
    292,
    293,
    294,
    295,
    296,
    297,
    298,
    21,
    299,
    300,
    301,
    22,
    302,
    303,
    304,
    305,
    invalidMethod,
    invalidMethod,
    invalidMethod,
    23,
    306,
    307,
    308,
    24,
    309,
    310,
    311,
    25,
    312,
    313,
    314,
    315,
    316,
    317,
    318,
    26,
    319,
    320,
    321,
    322,
    323,
    324,
    325,
    27,
    326,
    327,
    328,
    329,
    330,
    331,
    332,
    28,
    333,
    334,
    335,
    29,
    336,
    337,
    338,
    30,
    339,
    340,
    341,
    31,
    342,
    343,
    344,
    345,
    346,
    32,
    347,
    348,
    33,
    349,
    350,
    351,
    352,
    invalidMethod,
    invalidMethod,
    353,
    354,
    355,
    34,
    356,
    357,
    35,
    358,
    36,
    359,
    360,
    361,
    37,
    362,
    363,
    38,
    364,
    365,
    366,
    39,
    367,
    368,
    40,
    369,
    370,
    371,
    372,
    373,
    449,
    450,
    451,
    452,
    55,
    453,
    41,
    380,
    381,
    382,
    383,
    454,
    385,
    386,
    387,
    455,
    456,
    390,
    invalidMethod,
    invalidMethod,
    42,
    391,
    392,
    457,
    394,
    395,
    458,
    invalidMethod,
    43,
    397,
    44,
    398,
    399,
    400,
    401,
    45,
    402,
    403,
    404,
    405,
    46,
    406,
    47,
    407,
    408,
    48,
    409,
    410,
    411,
    49,
    412,
    413,
    414,
    50,
    415,
    416,
    417,
    418,
    51,
    419,
    420,
    52,
    421,
    422,
    53,
    423,
    424,
    425,
    426,
    427,
    428,
    429,
    430,
    431,
    432,
    433,
    434,
    435,
    436,
    54,
    437,
    438,
    invalidMethod,
    invalidMethod,
    439,
    invalidMethod,
    invalidMethod,
    invalidMethod,
    440,
    441,
    invalidMethod,
    invalidMethod,
    442,
    invalidMethod,
    invalidMethod,
    invalidMethod,
    443,
    444,
    445,
    invalidMethod,
    446,
    invalidMethod,
    447,
    448,
};
const GeneratedCpu::Image GeneratedCpu::mc_images[2] = {
    {mc_8086_dispatch_ids, 0x1005},
    {mc_8088_dispatch_ids, 0x1006},
};

const GeneratedCpu::MicrocodeId GeneratedCpu::mc_8086_dispatch_ids[512] = {
    56,
    57,
    58,
    59,
    60,
    invalidMethod,
    invalidMethod,
    invalidMethod,
    61,
    62,
    63,
    64,
    65,
    66,
    67,
    68,
    69,
    invalidMethod,
    invalidMethod,
    invalidMethod,
    70,
    71,
    72,
    73,
    74,
    75,
    76,
    77,
    78,
    79,
    80,
    81,
    82,
    83,
    84,
    85,
    0,
    86,
    87,
    88,
    1,
    89,
    90,
    91,
    2,
    92,
    93,
    94,
    3,
    95,
    96,
    97,
    98,
    99,
    100,
    101,
    102,
    103,
    104,
    invalidMethod,
    105,
    106,
    107,
    invalidMethod,
    108,
    109,
    110,
    111,
    112,
    113,
    invalidMethod,
    invalidMethod,
    invalidMethod,
    invalidMethod,
    invalidMethod,
    invalidMethod,
    114,
    115,
    116,
    invalidMethod,
    117,
    118,
    119,
    invalidMethod,
    120,
    121,
    invalidMethod,
    invalidMethod,
    4,
    122,
    123,
    124,
    125,
    126,
    127,
    invalidMethod,
    128,
    129,
    130,
    131,
    132,
    133,
    134,
    135,
    136,
    137,
    138,
    139,
    140,
    141,
    5,
    142,
    143,
    144,
    145,
    146,
    147,
    148,
    149,
    150,
    6,
    151,
    152,
    invalidMethod,
    153,
    154,
    155,
    156,
    157,
    158,
    159,
    160,
    161,
    162,
    163,
    invalidMethod,
    164,
    165,
    166,
    invalidMethod,
    7,
    167,
    168,
    169,
    8,
    170,
    171,
    172,
    173,
    174,
    175,
    invalidMethod,
    176,
    177,
    178,
    179,
    180,
    181,
    182,
    183,
    184,
    185,
    186,
    invalidMethod,
    9,
    187,
    188,
    189,
    190,
    invalidMethod,
    invalidMethod,
    invalidMethod,
    191,
    192,
    193,
    194,
    195,
    10,
    196,
    197,
    198,
    199,
    invalidMethod,
    invalidMethod,
    200,
    201,
    invalidMethod,
    invalidMethod,
    202,
    203,
    204,
    205,
    206,
    207,
    208,
    209,
    210,
    211,
    212,
    213,
    214,
    215,
    11,
    216,
    217,
    218,
    12,
    219,
    220,
    221,
    222,
    223,
    224,
    225,
    invalidMethod,
    invalidMethod,
    226,
    227,
    invalidMethod,
    invalidMethod,
    228,
    229,
    230,
    231,
    232,
    233,
    234,
    235,
    236,
    237,
    238,
    invalidMethod,
    239,
    240,
    241,
    invalidMethod,
    242,
    243,
    invalidMethod,
    invalidMethod,
    13,
    244,
    245,
    246,
    14,
    247,
    248,
    249,
    250,
    15,
    251,
    252,
    253,
    254,
    255,
    256,
    16,
    257,
    258,
    259,
    260,
    261,
    invalidMethod,
    invalidMethod,
    262,
    invalidMethod,
    invalidMethod,
    invalidMethod,
    17,
    263,
    264,
    265,
    266,
    267,
    18,
    268,
    269,
    270,
    271,
    272,
    273,
    274,
    275,
    276,
    277,
    278,
    279,
    280,
    281,
    282,
    283,
    19,
    284,
    285,
    20,
    286,
    287,
    288,
    289,
    290,
    291,
    292,
    293,
    294,
    295,
    296,
    297,
    298,
    21,
    299,
    300,
    301,
    22,
    302,
    303,
    304,
    305,
    invalidMethod,
    invalidMethod,
    invalidMethod,
    23,
    306,
    307,
    308,
    24,
    309,
    310,
    311,
    25,
    312,
    313,
    314,
    315,
    316,
    317,
    318,
    26,
    319,
    320,
    321,
    322,
    323,
    324,
    325,
    27,
    326,
    327,
    328,
    329,
    330,
    331,
    332,
    28,
    333,
    334,
    335,
    29,
    336,
    337,
    338,
    30,
    339,
    340,
    341,
    31,
    342,
    343,
    344,
    345,
    346,
    32,
    347,
    348,
    33,
    349,
    350,
    351,
    352,
    invalidMethod,
    invalidMethod,
    353,
    354,
    355,
    34,
    356,
    357,
    35,
    358,
    36,
    359,
    360,
    361,
    37,
    362,
    363,
    38,
    364,
    365,
    366,
    39,
    367,
    368,
    40,
    369,
    370,
    371,
    372,
    373,
    374,
    375,
    376,
    377,
    378,
    379,
    41,
    380,
    381,
    382,
    383,
    384,
    385,
    386,
    387,
    388,
    389,
    390,
    invalidMethod,
    invalidMethod,
    42,
    391,
    392,
    393,
    394,
    395,
    396,
    invalidMethod,
    43,
    397,
    44,
    398,
    399,
    400,
    401,
    45,
    402,
    403,
    404,
    405,
    46,
    406,
    47,
    407,
    408,
    48,
    409,
    410,
    411,
    49,
    412,
    413,
    414,
    50,
    415,
    416,
    417,
    418,
    51,
    419,
    420,
    52,
    421,
    422,
    53,
    423,
    424,
    425,
    426,
    427,
    428,
    429,
    430,
    431,
    432,
    433,
    434,
    435,
    436,
    54,
    437,
    438,
    invalidMethod,
    invalidMethod,
    439,
    invalidMethod,
    invalidMethod,
    invalidMethod,
    440,
    441,
    invalidMethod,
    invalidMethod,
    442,
    invalidMethod,
    invalidMethod,
    invalidMethod,
    443,
    444,
    445,
    invalidMethod,
    446,
    invalidMethod,
    447,
    448,
};
