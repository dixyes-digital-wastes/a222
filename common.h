#pragma once

#define setField(origin, mask, shift, val) \
    do { \
        (origin) &= (~(mask)); \
        (origin) |= ((val) << (shift)) & (mask); \
    } while (0)
#define getField(origin, mask, shift) (((origin) & (mask)) >> (shift))

