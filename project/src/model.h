#ifndef MODEL_H
#define MODEL_H

#include <stdint.h>

#define MODEL_IN_PIX 784

void model_infer(const uint8_t *px, int8_t *logits);

#endif
