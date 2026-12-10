/*
 * float_to_bmp.c
 *
 * Converts a binary file containing N*X 32-bit floats into a 24-bit BMP image.
 *
 * Layout assumption of the input file:
 *   The file contains N "frames", each frame contains X "filter" values
 *   stored contiguously, i.e. the value for frame f / filter x is at
 *   float index (f * X + x).
 *
 * Image mapping:
 *   - frames  -> x-axis (image width  = N)
 *   - filters -> y-axis (image height = X)
 *   - filter index 0 is drawn at the TOP of the image, filter X-1 at the BOTTOM
 *
 * Color mapping:
 *   Each float is linearly rescaled using the min/max found in the file and
 *   mapped onto a gradient from dark blue (low values) to light blue (high
 *   values).
 *
 * Usage:
 *   ./float_to_bmp -fr <N frames> -fi <X filters> <input file> <output file>
 *
 * Build:
 *   gcc -O2 -o float_to_bmp float_to_bmp.c -lm
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <errno.h>

#pragma pack(push, 1)
typedef struct {
    uint16_t bfType;      /* 'BM' */
    uint32_t bfSize;      /* size of the whole file in bytes */
    uint16_t bfReserved1;
    uint16_t bfReserved2;
    uint32_t bfOffBits;   /* offset to pixel data */
} BMPFileHeader;

typedef struct {
    uint32_t biSize;          /* size of this header (40) */
    int32_t  biWidth;
    int32_t  biHeight;
    uint16_t biPlanes;        /* must be 1 */
    uint16_t biBitCount;      /* 24 for RGB */
    uint32_t biCompression;   /* 0 = BI_RGB, no compression */
    uint32_t biSizeImage;     /* can be 0 for BI_RGB */
    int32_t  biXPelsPerMeter;
    int32_t  biYPelsPerMeter;
    uint32_t biClrUsed;
    uint32_t biClrImportant;
} BMPInfoHeader;
#pragma pack(pop)

/* Dark blue -> light blue gradient endpoints (R, G, B) */
#define COLOR_LOW_R  0
#define COLOR_LOW_G  0
#define COLOR_LOW_B  139   /* dark blue */

#define COLOR_HIGH_R 173
#define COLOR_HIGH_G 216
#define COLOR_HIGH_B 230   /* light blue */

static void usage(const char *prog) {
    fprintf(stderr,
        "Usage: %s -fr <N frames> -fi <X filters> <input file> <output file>\n",
        prog);
}

static uint8_t lerp_u8(uint8_t a, uint8_t b, double t) {
    double v = a + (b - a) * t;
    if (v < 0.0) v = 0.0;
    if (v > 255.0) v = 255.0;
    return (uint8_t)(v + 0.5);
}

int main(int argc, char *argv[]) {
    long N = -1;  /* number of frames  -> width  */
    long X = -1;  /* number of filters -> height */
    const char *input_path = NULL;
    const char *output_path = NULL;

    /* ---- parse arguments ---- */
    int i = 1;
    int positional_count = 0;
    while (i < argc) {
        if (strcmp(argv[i], "-fr") == 0) {
            if (i + 1 >= argc) { usage(argv[0]); return 1; }
            N = atol(argv[++i]);
        } else if (strcmp(argv[i], "-fi") == 0) {
            if (i + 1 >= argc) { usage(argv[0]); return 1; }
            X = atol(argv[++i]);
        } else {
            if (positional_count == 0) {
                input_path = argv[i];
            } else if (positional_count == 1) {
                output_path = argv[i];
            } else {
                fprintf(stderr, "Unexpected argument: %s\n", argv[i]);
                usage(argv[0]);
                return 1;
            }
            positional_count++;
        }
        i++;
    }

    if (N <= 0 || X <= 0 || !input_path || !output_path) {
        usage(argv[0]);
        return 1;
    }

    /* ---- read input file ---- */
    FILE *fin = fopen(input_path, "rb");
    if (!fin) {
        fprintf(stderr, "Error: could not open input file '%s': %s\n",
                input_path, strerror(errno));
        return 1;
    }

    size_t num_values = (size_t)N * (size_t)X;
    float *data = (float *)malloc(num_values * sizeof(float));
    if (!data) {
        fprintf(stderr, "Error: out of memory allocating %zu floats\n", num_values);
        fclose(fin);
        return 1;
    }

    size_t read_count = fread(data, sizeof(float), num_values, fin);
    if (read_count != num_values) {
        fprintf(stderr,
            "Error: expected %zu floats (N=%ld * X=%ld = %zu bytes), "
            "but only read %zu floats from '%s'.\n",
            num_values, N, X, num_values * sizeof(float), read_count, input_path);
        fclose(fin);
        free(data);
        return 1;
    }
    fclose(fin);

    /* ---- find min / max ---- */
    float min_val = data[0];
    float max_val = data[0];
    for (size_t k = 1; k < num_values; k++) {
        if (data[k] < min_val) min_val = data[k];
        if (data[k] > max_val) max_val = data[k];
    }

    double range = (double)max_val - (double)min_val;
    int constant_image = (range <= 0.0); /* avoid div-by-zero if all values equal */

    /* ---- prepare BMP dimensions ---- */
    int32_t width  = (int32_t)N; /* frames  -> x-axis */
    int32_t height = (int32_t)X; /* filters -> y-axis */

    int row_data_bytes = width * 3;                     /* 3 bytes per pixel (24bpp) */
    int row_padded_bytes = (row_data_bytes + 3) & ~3;    /* rows padded to multiple of 4 */

    uint32_t pixel_data_size = (uint32_t)row_padded_bytes * (uint32_t)height;
    uint32_t header_size = sizeof(BMPFileHeader) + sizeof(BMPInfoHeader);

    BMPFileHeader file_header;
    memset(&file_header, 0, sizeof(file_header));
    file_header.bfType = 0x4D42; /* 'BM' */
    file_header.bfSize = header_size + pixel_data_size;
    file_header.bfReserved1 = 0;
    file_header.bfReserved2 = 0;
    file_header.bfOffBits = header_size;

    BMPInfoHeader info_header;
    memset(&info_header, 0, sizeof(info_header));
    info_header.biSize = sizeof(BMPInfoHeader);
    info_header.biWidth = width;
    info_header.biHeight = height; /* positive => bottom-up row order */
    info_header.biPlanes = 1;
    info_header.biBitCount = 24;
    info_header.biCompression = 0; /* BI_RGB */
    info_header.biSizeImage = pixel_data_size;
    info_header.biXPelsPerMeter = 2835; /* ~72 DPI, arbitrary */
    info_header.biYPelsPerMeter = 2835;
    info_header.biClrUsed = 0;
    info_header.biClrImportant = 0;

    /* ---- open output file ---- */
    FILE *fout = fopen(output_path, "wb");
    if (!fout) {
        fprintf(stderr, "Error: could not open output file '%s': %s\n",
                output_path, strerror(errno));
        free(data);
        return 1;
    }

    fwrite(&file_header, sizeof(file_header), 1, fout);
    fwrite(&info_header, sizeof(info_header), 1, fout);

    uint8_t *row_buf = (uint8_t *)malloc(row_padded_bytes);
    if (!row_buf) {
        fprintf(stderr, "Error: out of memory allocating row buffer\n");
        free(data);
        fclose(fout);
        return 1;
    }
    memset(row_buf, 0, row_padded_bytes);

    /*
     * BMP with positive biHeight stores rows bottom-up: the first row
     * written to the file is the BOTTOM row of the displayed image.
     * We want filter index 0 to appear at the TOP of the image, so the
     * first file row (displayed bottom) must be filter index (X - 1),
     * and the last file row (displayed top) must be filter index 0.
     */
    for (int32_t file_row = 0; file_row < height; file_row++) {
        int32_t filter = height - 1 - file_row;

        for (int32_t frame = 0; frame < width; frame++) {
            float value = data[(size_t)frame * (size_t)X + (size_t)filter];
            double t = constant_image ? 0.5 : ((double)value - (double)min_val) / range;
            if (t < 0.0) t = 0.0;
            if (t > 1.0) t = 1.0;

            uint8_t r = lerp_u8(COLOR_LOW_R, COLOR_HIGH_R, t);
            uint8_t g = lerp_u8(COLOR_LOW_G, COLOR_HIGH_G, t);
            uint8_t b = lerp_u8(COLOR_LOW_B, COLOR_HIGH_B, t);

            /* BMP pixel order is BGR */
            size_t off = (size_t)frame * 3;
            row_buf[off + 0] = b;
            row_buf[off + 1] = g;
            row_buf[off + 2] = r;
        }
        /* padding bytes already zeroed */
        fwrite(row_buf, 1, row_padded_bytes, fout);
    }

    free(row_buf);
    free(data);
    fclose(fout);

    printf("Wrote %dx%d BMP to '%s' (min=%g, max=%g)\n",
           width, height, output_path, (double)min_val, (double)max_val);

    return 0;
}
