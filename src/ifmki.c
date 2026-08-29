/*
**  MKI to DIB filter for Susie32/64
**
**  Copyright(C) 2026 Ru^3
**  Based ifpi.c Copyright(C) 1999-2006 MIYASAKA Masaru <alkaid@coral.ocn.ne.jp>
*/

#define STRICT			/* enable strict type checking */
#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <malloc.h>

#include "spibase.h"
#include "mki2bmp.h"

#define IFMKI_VERSION	"0.20"		/* バージョン */


/* グローバル変数 */
const int NumInfo = 4;			/* プラグイン情報の情報数 */
const LPCSTR PluginInfo[] = {	/* プラグイン情報 */
	"00IN",
	"MAKI to DIB filter ver." IFMKI_VERSION " (C) Ru^3",
	"*.mki",
	"MAKI"
};


/* プロトタイプ宣言 */
int IsSupportedFormat(LPBYTE, DWORD, LPCSTR);
int GetImageInfo(SPI_FILE *, PictureInfo *);
int GetImage(SPI_FILE *, HANDLE *, HANDLE *, SPIPROC, LONG_PTR);

/*
**		.mki ファイルかどうかチェックする
*/
int IsSupportedFormat(LPBYTE buf, DWORD rbytes, LPCSTR filename)
{
	if (rbytes < 1096) return FALSE;	/* Mkiファイルの(最小)サイズ */
	return (memcmp(buf, "MAKI01", 6) == 0);
}


/*
**		.mki ファイルの各種情報を得る
*/
int GetImageInfo(SPI_FILE *fp, PictureInfo *lpInfo)
{
    int ret = SPI_ERROR_SUCCESS;
    MKIHeader mki;

	if (mki_read_header(fp, &mki) == false) {
        ret = SPI_ERROR_BROKEN_DATA;
		goto error;
	}

    SpiSetPictureInfo(lpInfo, 640, 400, 4, 0, 0, 0, 0, NULL);

#if 0
	if (mki.comment[0] != '\0' && mki.comment[0] != 0x1a) {
		uint8_t *text;
        size_t comment_size = 0;
        for (int i = 0; i < MKI_COMMENT_SIZE; i++) {
            if (mki.comment[i] == 0x1a) {
                break;
            }
            comment_size++;
        }
        if (comment_size > 0) {
            int spi_error = SpiAllocBuffer(&lpInfo->hInfo, &text, comment_size + 1);
            if (spi_error != SPI_ERROR_SUCCESS) {
                ret = SPI_ERROR_ALLOCATE_MEMORY;
                goto error;
            }
            memcpy(text, mki.comment, comment_size);
            text[comment_size] = '\0';
            SpiUnlockBuffer(&lpInfo->hInfo);
        }
	}
#endif

error:

	return ret;
}

static int create_4bit_dib(const uint8_t* screen,
    const uint8_t palette[16][3],
    HLOCAL* phBInfo,
    HLOCAL* phBImg,
    LPBITMAPINFO* ppbmi,
    LPBYTE* ppBits)
{
    DWORD rowbytes;
    int err;

    /* --- allocate bitmap buffers via Susie --- */
    err = SpiInitBitmap(
        phBInfo,
        ppbmi,
        phBImg,
        ppBits,
        &rowbytes,
        640,            /* width */
        400,            /* height */
        4,              /* 4bpp */
        16,             /* palettes */
        0, 0            /* density */
    );
    if (err != SPI_ERROR_SUCCESS)
        return err;

    /* --- set palette (RGBQUAD) --- */
    for (int i = 0; i < 16; ++i) {
        (*ppbmi)->bmiColors[i].rgbRed = palette[i][0];
        (*ppbmi)->bmiColors[i].rgbGreen = palette[i][1];
        (*ppbmi)->bmiColors[i].rgbBlue = palette[i][2];
        (*ppbmi)->bmiColors[i].rgbReserved = 0;
    }

    /* --- copy pixels (bottom-up) --- */
    for (int y = 0; y < 400; ++y) {
        const uint8_t* src = screen + (399 - y) * 640;
        LPBYTE dst = (*ppBits) + y * rowbytes;

        for (int x = 0; x < 640; x += 2) {
            uint8_t left = src[x] & 0x0F;
            uint8_t right = src[x + 1] & 0x0F;
            *dst++ = (left << 4) | right;
        }
    }

    return SPI_ERROR_SUCCESS;
}


/*
**		.mki ファイルの画像を展開する
*/
int GetImage(SPI_FILE *fp, HANDLE *pHBInfo, HANDLE *pHBImg,
             SPIPROC lpProgCallback, LONG_PTR lData)
{
    uint8_t *filebuf = NULL;
    size_t   filesize;
    MKIHeader hdr;
    uint8_t* screen = NULL;
    int ret = SPI_ERROR_INTERNAL;

    /* ---- read entire file ---- */
    filesize = SpiGetFileSize(fp);
    if (filesize == 0) {
        ret = SPI_ERROR_BROKEN_DATA;
        goto error;
    }
    filebuf = (uint8_t *)malloc(filesize);
    if (!filebuf) {
        ret = SPI_ERROR_ALLOCATE_MEMORY;
        goto error;
    }

    SpiSeek(fp, 0, FILE_BEGIN);
    if (SpiRead(filebuf, (DWORD)filesize, fp) != filesize) {
        ret = SPI_ERROR_FILE_READ;
        goto error;
    }

    if (lpProgCallback && lpProgCallback(10, 100, lData))
        goto cancel;

    /* ---- decode MKI (reuse your existing logic) ---- */
    uint8_t palette[16][3];

    if (!mki_decode_to_screen(filebuf, filesize, &hdr, palette, &screen)) {
        ret = SPI_ERROR_BROKEN_DATA;
        goto error;
    }

    if (lpProgCallback && lpProgCallback(70, 100, lData))
        goto cancel;

    /* ---- create 4bit DIB ---- */
    HLOCAL hBInfo = NULL;
    HLOCAL hBImg = NULL;
    LPBITMAPINFO pbmi = NULL;
    LPBYTE pBits = NULL;
    ret = create_4bit_dib(screen, palette,
        pHBInfo, &hBImg,
        &pbmi, &pBits);
    if (ret != SPI_ERROR_SUCCESS) goto error;

    *pHBImg = hBImg;

    if (lpProgCallback)
        lpProgCallback(100, 100, lData);

    ret = SPI_ERROR_SUCCESS;
    goto done;

cancel:
    ret = SPI_ERROR_CANCEL_EXPAND;

error:
    if (filebuf) free(filebuf);
    if (screen)  free(screen);
    return ret;

done:
    if (ret == SPI_ERROR_SUCCESS) {
        SpiUnlockBuffer(pHBInfo);
        SpiUnlockBuffer(pHBImg);
    }
    else {
        SpiFreeBuffer(pHBInfo);
        SpiFreeBuffer(pHBImg);
    }
    free(filebuf);
    free(screen);
    return ret;
}

