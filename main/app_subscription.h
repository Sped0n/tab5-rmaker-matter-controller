#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

void matter_subscribe_invalidate(void);
void matter_subscribe_all(bool force_all);

#ifdef __cplusplus
}
#endif
