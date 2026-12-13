/*
 * SPDX-License-Identifier: MIT
 */

#include "mtl_iosurface.h"

#include <Foundation/Foundation.h>
#include <IOSurface/IOSurfaceRef.h>

mtl_iosurface *
mtl_new_iosurface(const struct mtl_iosurface_plane *planes,
                  uint32_t plane_count)
{
   @autoreleasepool {
      NSMutableDictionary *properties = [NSMutableDictionary dictionaryWithDictionary:@{
         (id)kIOSurfaceWidth : @(planes[0].width_px),
         (id)kIOSurfaceHeight : @(planes[0].height_px),
         (id)kIOSurfaceBytesPerElement : @(planes[0].bytes_per_element),
         (id)kIOSurfaceElementWidth : @(planes[0].element_width_px),
         (id)kIOSurfaceElementHeight : @(planes[0].element_height_px),
      }];

      if (plane_count > 1) {
         NSMutableArray *plane_info = [NSMutableArray arrayWithCapacity:plane_count];
         for (uint32_t i = 0; i < plane_count; i++) {
            [plane_info addObject:@{
               (id)kIOSurfacePlaneWidth : @(planes[i].width_px),
               (id)kIOSurfacePlaneHeight : @(planes[i].height_px),
               (id)kIOSurfacePlaneBytesPerElement : @(planes[i].bytes_per_element),
               (id)kIOSurfacePlaneElementWidth : @(planes[i].element_width_px),
               (id)kIOSurfacePlaneElementHeight : @(planes[i].element_height_px),
            }];
         }
         properties[(id)kIOSurfacePlaneInfo] = plane_info;
      }

      return IOSurfaceCreate((CFDictionaryRef)properties);
   }
}
