/*
 * Copyright © 2022 Collabora Ltd. and Red Hat Inc.
 * Copyright 2025 LunarG, Inc.
 * Copyright 2025 Google LLC
 * SPDX-License-Identifier: MIT
 */

#ifndef KK_EVENT_H
#define KK_EVENT_H 1

#include "kk_private.h"

#include "kosmickrisp/bridge/mtl_types.h"

#include "util/simple_mtx.h"

#include "vk_object.h"

struct kk_bo;

struct kk_event {
   struct vk_object_base base;
   struct kk_bo *bo;

   uint64_t addr;
   VkResult *status;

   /* Present when the event is shared with Metal (VK_EXT_metal_objects). Odd
    * values mean set, as in MoltenVK. */
   mtl_shared_event *shared_event;
   simple_mtx_t shared_mutex;
   /* Latest value set on, or scheduled for, shared_event */
   uint64_t shared_value;
};

VK_DEFINE_NONDISP_HANDLE_CASTS(kk_event, base, VkEvent, VK_OBJECT_TYPE_EVENT)

/* Device-side set or reset of a shared event, signaled on the queue once the
 * command buffer that recorded it completes */
struct kk_shared_event_op {
   struct kk_event *event;
   bool set;
};

uint64_t kk_event_shared_transition(struct kk_event *event, bool set);

#endif /* KK_EVENT_H */
