/* SPDX-License-Identifier: GPL-2.0-or-later
 * Extract Play and Synth firmware from owner-supplied Intel HEX updates.
 * The firmware is never embedded in the emulator or its source repository.
 */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define IMAGE_MAX (4u * 1024u * 1024u)

static unsigned hex_byte(const char *text)
{
    unsigned value;
    if (sscanf(text, "%2x", &value) != 1) {
        fprintf(stderr, "Invalid Intel HEX byte: %.2s\n", text);
        exit(1);
    }
    return value;
}

static uint32_t le32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
           (uint32_t)p[3] << 24;
}

static const char *name_for(uint32_t base)
{
    switch (base) {
    case 0x00000000: return "play-k66";
    case 0x60020000: return "play-rt";
    case 0x60030000: return "play-plus";
    case 0x60040000: return "synth";
    default: return NULL;
    }
}

static void save_image(const char *out_dir, uint8_t *image,
                       uint32_t base, size_t length)
{
    const char *name = name_for(base);
    char path[4096];
    uint32_t reset;
    FILE *out;
    if (!name || length < 8) {
        fprintf(stderr, "Unsupported firmware image at 0x%08x\n", base);
        exit(1);
    }
    reset = le32(image + 4);
    if (!(reset & 1) || reset - 1 < base || reset - 1 >= base + length) {
        fprintf(stderr, "%s has an invalid reset vector: 0x%08x\n", name, reset);
        exit(1);
    }
    if (snprintf(path, sizeof(path), "%s/%s.bin", out_dir, name) >=
        (int)sizeof(path)) {
        fprintf(stderr, "Output path too long\n");
        exit(1);
    }
    out = fopen(path, "wb");
    if (!out || fwrite(image, 1, length, out) != length || fclose(out)) {
        fprintf(stderr, "Cannot write %s: %s\n", path, strerror(errno));
        exit(1);
    }
    printf("%s: %zu bytes at 0x%08x, reset 0x%08x\n",
           name, length, base, reset);
}

int main(int argc, char **argv)
{
    FILE *input;
    char line[1024];
    uint8_t *image, *written;
    uint32_t upper = 0, base = UINT32_MAX;
    size_t length = 0;
    unsigned streams = 0, line_number = 0;
    if (argc != 3) {
        fprintf(stderr, "Usage: %s owner-firmware.ppf-or-psf output-directory\n", argv[0]);
        return 2;
    }
    input = fopen(argv[1], "rb");
    if (!input) {
        perror(argv[1]);
        return 1;
    }
    image = malloc(IMAGE_MAX);
    written = malloc(IMAGE_MAX);
    if (!image || !written) {
        perror("Allocating firmware image");
        return 1;
    }
    memset(image, 0xff, IMAGE_MAX);
    memset(written, 0, IMAGE_MAX);
    while (fgets(line, sizeof(line), input)) {
        line_number++;
        size_t chars = strcspn(line, "\r\n");
        if (!chars) continue;
        if (line[0] != ':' || chars < 11 || (chars & 1) == 0) {
            fprintf(stderr, "Intel HEX line %u has an invalid header\n", line_number);
            return 1;
        }
        unsigned count = hex_byte(line + 1);
        if (chars != 11 + count * 2) {
            fprintf(stderr, "Intel HEX line %u has an invalid length\n", line_number);
            return 1;
        }
        uint8_t record[260];
        for (unsigned i = 0; i < count + 5; i++) {
            record[i] = hex_byte(line + 1 + i * 2);
        }
        unsigned checksum = 0;
        for (unsigned i = 0; i < count + 5; i++) checksum += record[i];
        if ((checksum & 255) || record[0] != count) {
            fprintf(stderr, "Intel HEX line %u has a bad checksum\n", line_number);
            return 1;
        }
        unsigned offset = record[1] << 8 | record[2];
        unsigned kind = record[3];
        if (kind == 0) {
            uint32_t address = upper + offset;
            if (base == UINT32_MAX) {
                base = address;
                if (!name_for(base)) {
                    fprintf(stderr, "Unexpected image start: 0x%08x\n", base);
                    return 1;
                }
            }
            if (address < base || (uint64_t)address + count >
                (uint64_t)base + IMAGE_MAX) {
                fprintf(stderr, "Intel HEX line %u is outside the image\n", line_number);
                return 1;
            }
            size_t start = address - base;
            for (unsigned i = 0; i < count; i++) {
                if (written[start + i] && image[start + i] != record[4 + i]) {
                    fprintf(stderr, "Intel HEX line %u overlaps conflicting data\n", line_number);
                    return 1;
                }
                image[start + i] = record[4 + i];
                written[start + i] = 1;
            }
            if (start + count > length) length = start + count;
        } else if (kind == 1 && count == 0) {
            if (base == UINT32_MAX) {
                fprintf(stderr, "Empty firmware stream\n");
                return 1;
            }
            save_image(argv[2], image, base, length);
            streams++;
            memset(image, 0xff, IMAGE_MAX);
            memset(written, 0, IMAGE_MAX);
            base = UINT32_MAX;
            upper = 0;
            length = 0;
        } else if (kind == 4 && count == 2) {
            upper = (uint32_t)(record[4] << 8 | record[5]) << 16;
        } else if (kind == 2 && count == 2) {
            upper = (record[4] << 8 | record[5]) << 4;
        } else if ((kind == 3 || kind == 5) && count == 4) {
            /* Reset vector in the emitted image is checked above. */
        } else {
            fprintf(stderr, "Intel HEX line %u has unsupported record type %u\n",
                    line_number, kind);
            return 1;
        }
    }
    if (ferror(input) || base != UINT32_MAX || !streams) {
        fprintf(stderr, "Incomplete firmware Intel HEX stream\n");
        return 1;
    }
    fclose(input);
    free(image);
    free(written);
    return 0;
}
