#pragma once

#define A222AlignUp(value, align) (((value) + ((align) - 1)) & (~((align) - 1)))
