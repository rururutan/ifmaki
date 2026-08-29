/**
 * @file mki_to_bmp.c
 * @brief Implementation of the MKI -> BMP conversion library.
 *
 * This file implements the public API declared in mki_to_bmp.h.
 *
 * Compile with:
 *   gcc -std=c99 -Wall -O2 -o libmki_to_bmp mki_to_bmp.c
 *
 * @note The library assumes that the MKI data follows the
 *        specification from the "mkbible.txt" document.
 */

#include "mki2bmp.h"
#include "spibase.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

/* -----------------------------------------------------------------------
 *  Internal constants and types
 * ----------------------------------------------------------------------- */

/** Size of the MKI header in bytes. */
#define MKI_HEADER_SIZE      48
/** Size of the palette section in bytes. */
#define MKI_PALETTE_SIZE     48
/** Size of the FlagA section in bytes. */
#define MKI_FLAGA_SIZE       1000

/* -----------------------------------------------------------------------
 *  Helper functions (static, not part of the public API)
 * ----------------------------------------------------------------------- */

/**
 * @brief Read a 16‑bit value stored in big‑endian order.
 *
 * @param p Pointer to the 2 bytes.
 * @return The value as uint16_t.
 */
static inline uint16_t be16(const uint8_t *p)
{
    return ((uint16_t)p[0] << 8) | p[1];
}

/** Read a 16-bit value stored in little-endian order. */
static inline uint16_t le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

/**
 * @brief Parse the MKI header from the data buffer.
 *
 * @param data      Pointer to the MKI data buffer.
 * @param data_len  Length of the buffer in bytes.
 * @param hdr       Pointer to MKIHeader to be filled.
 * @return 0 on success, negative on failure.
 */
static int parse_header(const uint8_t *data, size_t data_len, MKIHeader *hdr)
{
    if (data_len < MKI_HEADER_SIZE)
        return -1;

    memcpy(hdr->magic, data, 8);
    hdr->flagb_size   = be16(&data[32]);
    hdr->pixela_size  = be16(&data[34]);
    hdr->pixelb_size  = be16(&data[36]);
    hdr->ext_flags    = be16(&data[38]);
    hdr->x_start      = be16(&data[40]);
    hdr->y_start      = be16(&data[42]);
    hdr->x_end        = be16(&data[44]);
    hdr->y_end        = be16(&data[46]);

    return 0;
}

/**
 * @brief Parse the 16‑color palette from the MKI data.
 *
 * @param data        Pointer to the MKI data buffer.
 * @param data_len    Length of the buffer in bytes.
 * @param palette     Output array [16][3] of RGB values.
 * @return 0 on success, negative on failure.
 */
static int parse_palette(const uint8_t *data, size_t data_len,
                         uint8_t palette[16][3])
{
    int x68k_palette;

    if (data_len < MKI_HEADER_SIZE + MKI_PALETTE_SIZE)
        return -1;

    const uint8_t *p = data + MKI_HEADER_SIZE; /* offset 48 */
    x68k_palette = memcmp(data + 8, "X68K", 4) == 0;

    for (int i = 0; i < 16; ++i) {
        uint8_t r = p[i * 3 + 1];
        uint8_t g = p[i * 3 + 0];
        uint8_t b = p[i * 3 + 2];
        /* PC-98-class MKI stores 4-bit components with the low nibble filled
         * with ones (except zero). X68000 images use finer palette values and
         * must retain all stored bits. */
        if (!x68k_palette) {
            r = (uint8_t)((r & 0xf0) | (r >> 4));
            g = (uint8_t)((g & 0xf0) | (g >> 4));
            b = (uint8_t)((b & 0xf0) | (b >> 4));
        }
        palette[i][0] = r; /* R */
        palette[i][1] = g; /* G */
        palette[i][2] = b; /* B */
    }
    return 0;
}

/**
 * @brief Build the 320×400 virtual screen (0/1) from FlagA and FlagB.
 *
 * @param flagA          Pointer to the FlagA data (1000 bytes).
 * @param flagB          Pointer to the FlagB data (variable length).
 * @param flagB_avail    Length of FlagB data in bytes.
 * @param virt           Output buffer (320×400 bytes) to be filled.
 * @return 0 on success, negative on failure.
 */
static int build_virtual_screen(const uint8_t *flagA,
                               const uint8_t *flagB, size_t flagB_avail,
                               uint8_t *virt)
{
    memset(virt, 0, 320 * 400);

    size_t flagB_idx = 0;

    for (int block = 0; block < 8000; ++block) {
        int byte_idx = block >> 3;   /* block / 8 */
        int bit_idx  = block & 7;    /* block % 8 */
        int bit = (flagA[byte_idx] >> (7 - bit_idx)) & 1;   /* MSB→LSB */

        int row = block / 80;
        int col = block % 80;

        if (!bit)
            continue;

        if (flagB_idx + 1 >= flagB_avail)
            return -1;

        uint16_t block_data = ((uint16_t)flagB[flagB_idx] << 8) | flagB[flagB_idx + 1];
        flagB_idx += 2;

        /* Expand the 16‑bit bitmap into 0/1 values */
        for (int dy = 0; dy < 4; ++dy) {
            for (int dx = 0; dx < 4; ++dx) {
                int bit_pos = 15 - (dy * 4 + dx);   /* 15→0 */
                int val = (block_data >> bit_pos) & 1;
                int y = row * 4 + dy;
                int x = col * 4 + dx;
                virt[y * 320 + x] = val;
            }
        }
    }
    return 0;
}

/**
 * @brief Build the final 640×400 4‑bit screen from the virtual screen
 *        and the pixel data sections.
 *
 * @param virt          Pointer to the 320×320 virtual screen.
 * @param pixelA        Pointer to PixelDataA (upper 200 lines).
 * @param pixelA_avail  Length of PixelDataA in bytes.
 * @param pixelB        Pointer to PixelDataB (lower 200 lines).
 * @param pixelB_avail  Length of PixelDataB in bytes.
 * @param screen        Output buffer (640×400 bytes) to be filled.
 * @return 0 on success, negative on failure.
 */
static int build_actual_screen(const uint8_t *virt,
                               const uint8_t *pixelA, size_t pixelA_avail,
                               const uint8_t *pixelB, size_t pixelB_avail,
                               uint8_t *screen)
{
    size_t idxA = 0, idxB = 0;

    for (int y = 0; y < 400; ++y) {
        const uint8_t* stream;
        size_t* pidx;
        size_t avail;

        if (y < 200) {
            stream = pixelA;
            pidx = &idxA;
            avail = pixelA_avail;
        }
        else {
            stream = pixelB;
            pidx = &idxB;
            avail = pixelB_avail;
        }

        for (int vx = 0; vx < 320; ++vx) {
            int vbit = virt[y * 320 + vx];
            int rx = vx * 2;

            if (vbit == 0) {
                screen[y * 640 + rx]     = 0;
                screen[y * 640 + rx + 1] = 0;
            } else {
                if (*pidx >= avail)
                    return -1;
                uint8_t p = stream[(*pidx)++];
                screen[y * 640 + rx]     = (p >> 4) & 0x0F;
                screen[y * 640 + rx + 1] = p & 0x0F;
            }
        }
        if (y < 200)
            idxA = (*pidx);
        else
            idxB = (*pidx);
    }
    return 0;
}


/**
 * @brief Restore the original image by applying vertical XOR decoding.
 *
 * The MAKI format stores pixel data as vertical differences.
 * This function reconstructs the original image by XOR-ing each
 * pixel with the pixel located `step` lines above it.
 *
 * For MAKI01A images, the step is 2 lines.
 * For MAKI01B images, the step is 4 lines.
 *
 * This operation must be performed after the 640×400 4-bit screen
 * has been fully reconstructed from the virtual screen and pixel data,
 * and before converting the image to BMP format.
 *
 * @param screen  Pointer to the 640×400 screen buffer (one byte per pixel).
 * @param width   Width of the screen in pixels (must be 640).
 * @param height  Height of the screen in pixels (must be 400).
 * @param step    Vertical XOR step (2 for MAKI01A, 4 for MAKI01B).
 */
static void apply_vertical_xor(uint8_t *screen,
                               int width, int height,
                               int step)
{
    for (int y = step; y < height; ++y) {
        uint8_t *cur  = screen + y * width;
        uint8_t *prev = screen + (y - step) * width;
        for (int x = 0; x < width; ++x) {
            cur[x] ^= prev[x];
        }
    }
}

/**
 * @brief Write a 4‑bit BMP image into a memory buffer.
 *
 * The BMP is written in the standard Windows BMP format
 * with a 14‑byte file header, a 40‑byte BITMAPINFOHEADER,
 * a 16‑entry palette (4 bytes each), and the pixel data.
 *
 * @param screen       Pointer to the 640×400 4‑bit screen buffer.
 * @param palette      16×3 RGB palette in B,G,R order.
 * @param bmp          Output pointer that will receive the BMP buffer.
 * @param bmp_len      Output pointer that will receive the BMP size.
 * @return 0 on success, negative on failure.
 */
static int write_bmp_to_buffer(const uint8_t *screen,
                               const uint8_t palette[16][3],
                               uint8_t **bmp, size_t *bmp_len)
{
    const int width  = 640;
    const int height = 400;
    const int bit_count = 4;

    /* Row size must be a multiple of 4 bytes. */
    int row_size = ((width * bit_count + 31) / 32) * 4;  /* 320 bytes */
    int pixel_data_size = row_size * height;            /* 128000 bytes */
    int file_size = 14 + 40 + 64 + pixel_data_size;     /* 128118 bytes */

    uint8_t *buf = malloc(file_size);
    if (!buf)
        return -1;
    size_t pos = 0;

    /* BMP File Header (14 bytes) */
    buf[pos++] = 'B';
    buf[pos++] = 'M';
    buf[pos++] = file_size & 0xFF;
    buf[pos++] = (file_size >> 8) & 0xFF;
    buf[pos++] = (file_size >> 16) & 0xFF;
    buf[pos++] = (file_size >> 24) & 0xFF;
    /* Reserved (4 bytes) */
    buf[pos++] = 0; buf[pos++] = 0; buf[pos++] = 0; buf[pos++] = 0;
    /* Offset to pixel data */
    uint32_t offset = 14 + 40 + 64;
    buf[pos++] = offset & 0xFF;
    buf[pos++] = (offset >> 8) & 0xFF;
    buf[pos++] = (offset >> 16) & 0xFF;
    buf[pos++] = (offset >> 24) & 0xFF;

    /* DIB Header (BITMAPINFOHEADER, 40 bytes) */
    /* header size */
    buf[pos++] = 40; buf[pos++] = 0; buf[pos++] = 0; buf[pos++] = 0;
    /* width */
    buf[pos++] = width & 0xFF; buf[pos++] = (width >> 8) & 0xFF;
    buf[pos++] = (width >> 16) & 0xFF; buf[pos++] = (width >> 24) & 0xFF;
    /* height */
    buf[pos++] = height & 0xFF; buf[pos++] = (height >> 8) & 0xFF;
    buf[pos++] = (height >> 16) & 0xFF; buf[pos++] = (height >> 24) & 0xFF;
    /* planes */
    buf[pos++] = 1; buf[pos++] = 0;
    /* bit count */
    buf[pos++] = bit_count; buf[pos++] = 0;
    /* compression (BI_RGB) */
    buf[pos++] = 0; buf[pos++] = 0; buf[pos++] = 0; buf[pos++] = 0;
    /* image size (pixel data) */
    buf[pos++] = pixel_data_size & 0xFF; buf[pos++] = (pixel_data_size >> 8) & 0xFF;
    buf[pos++] = (pixel_data_size >> 16) & 0xFF; buf[pos++] = (pixel_data_size >> 24) & 0xFF;
    /* X pixels per meter */
    buf[pos++] = 0; buf[pos++] = 0; buf[pos++] = 0; buf[pos++] = 0;
    /* Y pixels per meter */
    buf[pos++] = 0; buf[pos++] = 0; buf[pos++] = 0; buf[pos++] = 0;
    /* colors used */
    buf[pos++] = 16; buf[pos++] = 0; buf[pos++] = 0; buf[pos++] = 0;
    /* important colors */
    buf[pos++] = 0; buf[pos++] = 0; buf[pos++] = 0; buf[pos++] = 0;

    /* Palette (16 × 4 bytes) */
    for (int i = 0; i < 16; ++i) {
        /* BMP palette order: B, G, R, 0 */
        buf[pos++] = palette[i][2];
        buf[pos++] = palette[i][1];
        buf[pos++] = palette[i][0];
        buf[pos++] = 0;
    }

    /* Pixel data (bottom‑up) */
    for (int y = height - 1; y >= 0; --y) {
        const uint8_t *row_start = screen + y * width;
        for (int x = 0; x < width; x += 2) {
            uint8_t left  = row_start[x] & 0x0F;
            uint8_t right = row_start[x + 1] & 0x0F;
            uint8_t packed = (left << 4) | right;
            buf[pos++] = packed;
        }
    }

    if (pos != (size_t)file_size) {
        free(buf);
        return -1;
    }

    *bmp = buf;
    *bmp_len = file_size;
    return 0;
}

/**
 * @brief Read the entire contents of a file into a newly allocated buffer.
 *
 * @param path  Path to the file to read.
 * @param buf   Output pointer that will receive the buffer.
 * @param size  Output pointer that will receive the size.
 * @return 0 on success, negative on failure.
 */
static int read_file(const char *path, uint8_t **buf, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;

    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return -1;
    }
    long sz = ftell(f);
    if (sz < 0) {
        fclose(f);
        return -1;
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return -1;
    }

    uint8_t *data = malloc((size_t)sz);
    if (!data) {
        fclose(f);
        return -1;
    }

    size_t read_bytes = fread(data, 1, sz, f);
    fclose(f);

    if (read_bytes != (size_t)sz) {
        free(data);
        return -1;
    }

    *buf = data;
    *size = (size_t)sz;
    return 0;
}

/* -----------------------------------------------------------------------
 *  Public API implementation
 * ----------------------------------------------------------------------- */

static bool mki_parse_header_from_memory(const uint8_t* data,
    size_t data_len,
    MKIHeader* hdr)
{
    if (!data || !hdr || data_len < MKI_HEADER_SIZE)
        return false;

    memset(hdr, 0, sizeof(*hdr));

    memcpy(hdr->magic, data, 8);

    if (memcmp(hdr->magic, "MAKI01A ", 8) != 0 &&
        memcmp(hdr->magic, "MAKI01B ", 8) != 0) {
        return false;
    }

    /* comment / USER (offset 8, terminated by EOF 0x1A) */
    for (int i = 0; i < MKI_COMMENT_SIZE; ++i) {
        uint8_t c = data[8 + i];
        if (c == 0x1A)
            break;
        hdr->comment[i] = (char)c;
    }

    hdr->flagb_size = be16(&data[32]);
    hdr->pixela_size = be16(&data[34]);
    hdr->pixelb_size = be16(&data[36]);
    hdr->ext_flags = be16(&data[38]);
    hdr->x_start = be16(&data[40]);
    hdr->y_start = be16(&data[42]);
    hdr->x_end = be16(&data[44]);
    hdr->y_end = be16(&data[46]);

    /* check range */
//    if (hdr->flagb_size >= 0x3E80) return false;
//    if (hdr->pixela_size >= 0xFA00) return false;
//    if (hdr->pixelb_size >= 0xFA00) return false;

    return true;
}

bool mki_read_header(SPI_FILE* fp, MKIHeader* hdr)
{
    uint8_t buf[MKI_HEADER_SIZE];

    if (!fp || !hdr)
        return false;

    if (SpiSeek(fp, 0, FILE_BEGIN) != SPI_ERROR_SUCCESS)
        return false;

    if (SpiRead(buf, sizeof(buf), fp) != sizeof(buf))
        return false;

    return mki_parse_header_from_memory(buf, sizeof(buf), hdr);
}

bool mki_decode_to_screen(const uint8_t *data, size_t data_len,
                          MKIHeader *hdr,
                          uint8_t palette[16][3],
                          uint8_t **out_screen)
{
    uint8_t *virt = NULL;
    uint8_t *screen = NULL;

    if (!data || !hdr || !palette || !out_screen)
        return false;

    /* ---- read header (already validated magic) ---- */
    if (!mki_parse_header_from_memory(data, data_len, hdr))
        return false;

    /* Some early encoders wrote only the three section sizes in host
     * (little-endian) byte order. Prefer the specified big-endian values,
     * but accept the swapped sizes when the specified layout cannot fit and
     * the swapped layout accounts for the complete file. */
    {
        const size_t fixed_size = MKI_HEADER_SIZE + MKI_PALETTE_SIZE + MKI_FLAGA_SIZE;
        size_t be_total = fixed_size + (size_t)hdr->flagb_size +
                          hdr->pixela_size + hdr->pixelb_size;
        if (be_total > data_len) {
            uint16_t flagb_le = le16(&data[32]);
            uint16_t pixela_le = le16(&data[34]);
            uint16_t pixelb_le = le16(&data[36]);
            size_t le_total = fixed_size + (size_t)flagb_le + pixela_le + pixelb_le;
            if (le_total != data_len)
                return false;
            hdr->flagb_size = flagb_le;
            hdr->pixela_size = pixela_le;
            hdr->pixelb_size = pixelb_le;
        }
    }

    /* ---- parse palette ---- */
    if (parse_palette(data, data_len, palette) < 0)
        return false;

    /* ---- calculate offsets ---- */
    size_t offset = MKI_HEADER_SIZE + MKI_PALETTE_SIZE + MKI_FLAGA_SIZE;

    const uint8_t *flagA = data + MKI_HEADER_SIZE + MKI_PALETTE_SIZE;
    const uint8_t *flagB = data + offset;

    size_t flagB_avail = data_len - offset;
    offset += hdr->flagb_size;   /* 目安として進める */

    const uint8_t* pixelA = (offset < data_len) ? data + offset : NULL;
    size_t pixelA_avail = (offset < data_len) ? data_len - offset : 0;
    offset += hdr->pixela_size;

    const uint8_t* pixelB = (offset < data_len) ? data + offset : NULL;
    size_t pixelB_avail = (offset < data_len) ? data_len - offset : 0;


    /* ---- virtual screen ---- */
    virt = (uint8_t *)calloc(320 * 400, 1);
    if (!virt)
        goto error;

    if (build_virtual_screen(flagA, flagB, flagB_avail, virt) < 0)
        goto error;

    /* ---- actual screen (4bit index per byte) ---- */
    screen = (uint8_t *)calloc(640 * 400, 1);
    if (!screen)
        goto error;

    if (build_actual_screen(virt,
                            pixelA, pixelA_avail,
                            pixelB, pixelB_avail,
                            screen) < 0)
        goto error;

    /* ---- vertical XOR restore ---- */
    if (memcmp(hdr->magic, "MAKI01A ", 8) == 0) {
        apply_vertical_xor(screen, 640, 400, 2);
    } else if (memcmp(hdr->magic, "MAKI01B ", 8) == 0) {
        apply_vertical_xor(screen, 640, 400, 4);
    } else {
        goto error;
    }

    free(virt);
    *out_screen = screen;
    return true;

error:
    if (virt) free(virt);
    if (screen) free(screen);
    return false;
}
