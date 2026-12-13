/*
 * SPDX-License-Identifier: MIT
 */

#ifndef MTL_IOSURFACE_H
#define MTL_IOSURFACE_H 1

#include "mtl_types.h"

#include <stdint.h>

struct mtl_iosurface_plane {
   uint32_t width_px;
   uint32_t height_px;
   uint32_t bytes_per_element;
   uint32_t element_width_px;
   uint32_t element_height_px;
};

mtl_iosurface *mtl_new_iosurface(const struct mtl_iosurface_plane *planes,
                                 uint32_t plane_count);

#endif /* MTL_IOSURFACE_H */
