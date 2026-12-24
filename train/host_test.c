/* Host-side verification of the quantized C model (compiled for the PC with gcc).
 * Usage: host_test [data/host_test dir]
 * Compile: gcc -O2 -I../project/src host_test.c ../project/src/model.c ../project/src/model_data.c -o host_test.exe -lm
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <time.h>
#include "model.h"

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : "data/host_test";
    char path[512];
    uint8_t *imgs, *labs;
    long sz;
    int n, correct = 0;

    snprintf(path, sizeof(path), "%s/images.bin", dir);
    FILE *fi = fopen(path, "rb");
    if (!fi) { perror(path); return 1; }
    snprintf(path, sizeof(path), "%s/labels.bin", dir);
    FILE *fl = fopen(path, "rb");
    if (!fl) { perror(path); return 1; }

    fseek(fi, 0, SEEK_END);
    sz = ftell(fi);
    rewind(fi);
    n = (int)(sz / 784);
    imgs = (uint8_t *)malloc((size_t)sz);
    labs = (uint8_t *)malloc((size_t)n);
    if (fread(imgs, 1, (size_t)sz, fi) != (size_t)sz) { fprintf(stderr, "read imgs failed\n"); return 1; }
    if (fread(labs, 1, (size_t)n, fl) != (size_t)n) { fprintf(stderr, "read labels failed\n"); return 1; }

    clock_t t0 = clock();
    for (int i = 0; i < n; i++) {
        int8_t logits[36];
        int best = 0;
        model_infer(imgs + (size_t)i * 784, logits);
        for (int k = 1; k < 36; k++) {
            if (logits[k] > logits[best]) best = k;
        }
        if (best == (int)labs[i]) correct++;
    }
    double dt = (double)(clock() - t0) / CLOCKS_PER_SEC;
    printf("host C test: %d/%d correct = %.2f%%, avg %.3f ms/sample (host CPU timing)\n",
           correct, n, 100.0 * correct / n, dt * 1000.0 / n);
    free(imgs);
    free(labs);
    return 0;
}
