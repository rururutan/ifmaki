#pragma once
#ifndef MKI2BMP_H
#define MKI2BMP_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "spibase.h"

/**
 * @file mki2bmp.h
 * @brief Public API for converting MKI (MAKI) image data to BMP format.
 *
 * This header defines the public interface for decoding MKI image data,
 * a proprietary 4-bit image format used on legacy Japanese PC systems,
 * into standard Windows-compatible 4-bit BMP images.
 *
 * The API supports decoding from both memory buffers and files, and also
 * provides lower-level helpers for Susie plug-in implementations.
 *
 * @note
 *   The MKI data is expected to conform to the specification described
 *   in the "mkbible.txt" document.
 */

#ifdef __cplusplus
extern "C" {
#endif

/** Maximum length of the user comment embedded in an MKI header. */
#define MKI_COMMENT_SIZE 24

/**
 * @struct MKIHeader
 * @brief Parsed header information of an MKI image.
 *
 * This structure represents the logical contents of the MKI file header.
 * All multi-byte numeric fields are converted to host endianness when read.
 *
 * The header is typically obtained by calling ::mki_read_header.
 */
typedef struct {
    char     magic[8];                  /**< Magic string ("MAKI01A " / "MAKI01B ") */
    uint16_t flagb_size;                /**< Size of FlagB section in bytes */
    uint16_t pixela_size;               /**< Size of PixelDataA section in bytes */
    uint16_t pixelb_size;               /**< Size of PixelDataB section in bytes */
    uint16_t ext_flags;                 /**< Extension flags (bit 0 = 200-line mode) */
    uint16_t x_start;                   /**< Viewport X start position */
    uint16_t y_start;                   /**< Viewport Y start position */
    uint16_t x_end;                     /**< Viewport X end position (exclusive) */
    uint16_t y_end;                     /**< Viewport Y end position (exclusive) */
    char     comment[MKI_COMMENT_SIZE]; /**< User comment (not null-terminated) */
} MKIHeader;

/**
 * @brief Read and parse an MKI header from a Susie SPI_FILE stream.
 *
 * This function reads the MKI header fields from the given SPI_FILE and
 * fills an ::MKIHeader structure with parsed values.
 *
 * The file position is advanced by the size of the MKI header and
 * related fixed sections as required by the format.
 *
 * @param fp   Pointer to an open SPI_FILE (file or memory).
 * @param hdr  Pointer to an ::MKIHeader structure to receive the result.
 *
 * @return true on success, false on failure.
 */
bool mki_read_header(SPI_FILE* fp, MKIHeader* hdr);

/**
 * @brief Decode MKI data into a raw 640x400 4-bit screen buffer.
 *
 * This function performs MKI decoding up to the stage where a linear
 * 640x400 4-bit-per-pixel screen buffer is produced.
 *
 * It is primarily intended for use in Susie plug-ins, where the caller
 * needs direct access to the decoded pixel data rather than a BMP file.
 *
 * @param data        Pointer to the MKI data in memory.
 * @param data_len    Size of the MKI data in bytes.
 * @param hdr         Pointer to an ::MKIHeader structure to receive header data.
 * @param palette     Output 16-entry RGB palette (palette[index][RGB]).
 * @param out_screen  Pointer to a variable that will receive the screen buffer.
 *                    The buffer is allocated internally.
 *
 * @return true on success, false on failure.
 *
 * @note
 *   The caller is responsible for freeing *out_screen* using free().
 */
bool mki_decode_to_screen(const uint8_t *data, size_t data_len,
                          MKIHeader *hdr,
                          uint8_t palette[16][3],
                          uint8_t **out_screen);

#ifdef __cplusplus
}
#endif

#endif /* MKI2BMP_H */
