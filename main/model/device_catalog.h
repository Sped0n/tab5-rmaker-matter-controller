#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

bool matter_device_catalog_is_fetchable(void);
void matter_device_catalog_prepare(void);
void matter_device_catalog_fetch(void);
void matter_device_catalog_fetch_complete(void);

#ifdef __cplusplus
}
#endif
