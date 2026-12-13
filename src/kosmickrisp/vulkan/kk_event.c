/*
 * Copyright © 2022 Collabora Ltd. and Red Hat Inc.
 * Copyright 2025 LunarG, Inc.
 * Copyright 2025 Google LLC
 * SPDX-License-Identifier: MIT
 */

#include "kk_event.h"

#include "kosmickrisp/bridge/mtl_bridge.h"
#include "kosmickrisp/bridge/mtl_encoder.h"
#include "kosmickrisp/bridge/vk_to_mtl_map.h"
#include "kk_bo.h"
#include "kk_cmd_buffer.h"
#include "kk_device.h"
#include "kk_entrypoints.h"

#include "vk_util.h"

#define KK_EVENT_MEM_SIZE sizeof(VkResult)

static_assert(sizeof(uint32_t) == KK_EVENT_MEM_SIZE, "Events are 32 bits");

/* Returns the next value that moves the shared event to the requested state,
 * or 0 if the latest set or scheduled state already matches. Values only grow
 * so that queue signals scheduled earlier never undo later ones. */
uint64_t
kk_event_shared_transition(struct kk_event *event, bool set)
{
   simple_mtx_lock(&event->shared_mutex);
   uint64_t value =
      MAX2(event->shared_value,
           mtl_shared_event_get_signaled_value(event->shared_event));
   uint64_t next = 0u;
   if ((value & 1u) != set) {
      next = value + 1u;
      value = next;
   }
   event->shared_value = value;
   simple_mtx_unlock(&event->shared_mutex);

   return next;
}

static void
kk_event_shared_signal(struct kk_event *event, bool set)
{
   uint64_t value = kk_event_shared_transition(event, set);
   if (value)
      mtl_shared_event_set_signaled_value(event->shared_event, value);
}

VKAPI_ATTR VkResult VKAPI_CALL
kk_CreateEvent(VkDevice device, const VkEventCreateInfo *pCreateInfo,
               const VkAllocationCallbacks *pAllocator, VkEvent *pEvent)
{
   VK_FROM_HANDLE(kk_device, dev, device);
   struct kk_event *event;
   VkResult result = VK_SUCCESS;

   event = vk_object_zalloc(&dev->vk, pAllocator, sizeof(*event),
                            VK_OBJECT_TYPE_EVENT);
   if (!event)
      return vk_error(dev, VK_ERROR_OUT_OF_HOST_MEMORY);

   /* TODO_KOSMICKRISP Bring back the heap. */
   result = kk_alloc_bo(dev, &dev->vk.base, KK_EVENT_MEM_SIZE,
                        KK_EVENT_MEM_SIZE, &event->bo);
   if (result != VK_SUCCESS) {
      vk_object_free(&dev->vk, pAllocator, event);
      return result;
   }

   event->status = event->bo->cpu;
   event->addr = event->bo->gpu;
   *event->status = VK_EVENT_RESET;

   vk_foreach_struct_const(sType, ext, pCreateInfo->pNext) {
      switch (sType) {
      case VK_STRUCTURE_TYPE_IMPORT_METAL_SHARED_EVENT_INFO_EXT: {
         const VkImportMetalSharedEventInfoEXT *info = ext;
         if (info->mtlSharedEvent) {
            if (event->shared_event)
               mtl_release(event->shared_event);
            event->shared_event = mtl_retain(info->mtlSharedEvent);
         }
         break;
      }
      case VK_STRUCTURE_TYPE_EXPORT_METAL_OBJECT_CREATE_INFO_EXT: {
         const VkExportMetalObjectCreateInfoEXT *info = ext;
         if (info->exportObjectType ==
                VK_EXPORT_METAL_OBJECT_TYPE_METAL_SHARED_EVENT_BIT_EXT &&
             event->shared_event == NULL)
            event->shared_event = mtl_new_shared_event(dev->mtl_handle);
         break;
      }
      default:
         break;
      }
   }

   if (event->shared_event) {
      simple_mtx_init(&event->shared_mutex, mtx_plain);
      event->shared_value =
         mtl_shared_event_get_signaled_value(event->shared_event);
   }

   *pEvent = kk_event_to_handle(event);

   return result;
}

VKAPI_ATTR void VKAPI_CALL
kk_DestroyEvent(VkDevice device, VkEvent _event,
                const VkAllocationCallbacks *pAllocator)
{
   VK_FROM_HANDLE(kk_device, dev, device);
   VK_FROM_HANDLE(kk_event, event, _event);

   if (!event)
      return;

   if (event->shared_event) {
      mtl_release(event->shared_event);
      simple_mtx_destroy(&event->shared_mutex);
   }

   kk_destroy_bo(dev, event->bo);

   vk_object_free(&dev->vk, pAllocator, event);
}

VKAPI_ATTR VkResult VKAPI_CALL
kk_GetEventStatus(VkDevice device, VkEvent _event)
{
   VK_FROM_HANDLE(kk_event, event, _event);

   if (event->shared_event) {
      return (mtl_shared_event_get_signaled_value(event->shared_event) & 1u)
                ? VK_EVENT_SET
                : VK_EVENT_RESET;
   }

   return *event->status;
}

VKAPI_ATTR VkResult VKAPI_CALL
kk_SetEvent(VkDevice device, VkEvent _event)
{
   VK_FROM_HANDLE(kk_event, event, _event);

   if (event->shared_event)
      kk_event_shared_signal(event, true);
   else
      *event->status = VK_EVENT_SET;

   return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL
kk_ResetEvent(VkDevice device, VkEvent _event)
{
   VK_FROM_HANDLE(kk_event, event, _event);

   if (event->shared_event)
      kk_event_shared_signal(event, false);
   else
      *event->status = VK_EVENT_RESET;

   return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL
kk_CmdSetEvent2(VkCommandBuffer commandBuffer, VkEvent _event,
                const VkDependencyInfo *pDependencyInfo)
{
   VK_FROM_HANDLE(kk_event, event, _event);
   VK_FROM_HANDLE(kk_cmd_buffer, cmd, commandBuffer);
   struct kk_device *dev = kk_cmd_buffer_device(cmd);

   enum mtl_stages after_stages = 0u;
   enum mtl_stages before_stages = 0u;
   vk_dependency_info_to_mtl(pDependencyInfo, &after_stages, &before_stages,
                             dev->vk.enabled_features.conditionalRendering);

   if (pDependencyInfo->dependencyFlags &
          VK_DEPENDENCY_ASYMMETRIC_EVENT_BIT_KHR ||
       before_stages == 0u) {
      /* Second half runs in CmdWaitEvents with the write in the middle. */
      before_stages = MTL_STAGE_DISPATCH;
   }

   after_stages |=
      kk_cmd_add_chained_barrier_stages(cmd, after_stages, before_stages);
   kk_cmd_barrier(cmd, after_stages, before_stages);

   libkk_write_u32(cmd, kk_grid_1d(1), true, event->addr, VK_EVENT_SET);

   if (event->shared_event) {
      util_dynarray_append(&cmd->shared_event_ops,
                           ((struct kk_shared_event_op){event, true}));
   }
}

VKAPI_ATTR void VKAPI_CALL
kk_CmdResetEvent2(VkCommandBuffer commandBuffer, VkEvent _event,
                  VkPipelineStageFlags2 stageMask)
{
   VK_FROM_HANDLE(kk_event, event, _event);
   VK_FROM_HANDLE(kk_cmd_buffer, cmd, commandBuffer);
   struct kk_device *dev = kk_cmd_buffer_device(cmd);

   enum mtl_stages stages = vk_pipeline_stages_to_mtl_stages(
      stageMask, true, dev->vk.enabled_features.conditionalRendering);
   stages |= kk_cmd_add_chained_barrier_stages(cmd, stages, MTL_STAGE_DISPATCH);
   kk_cmd_barrier(cmd, stages, MTL_STAGE_DISPATCH);

   libkk_write_u32(cmd, kk_grid_1d(1), true, event->addr, VK_EVENT_RESET);

   if (event->shared_event) {
      util_dynarray_append(&cmd->shared_event_ops,
                           ((struct kk_shared_event_op){event, false}));
   }
}

VKAPI_ATTR void VKAPI_CALL
kk_CmdWaitEvents2(VkCommandBuffer commandBuffer, uint32_t eventCount,
                  const VkEvent *pEvents,
                  const VkDependencyInfo *pDependencyInfos)
{
   VK_FROM_HANDLE(kk_cmd_buffer, cmd, commandBuffer);
   struct kk_device *dev = kk_cmd_buffer_device(cmd);
   enum mtl_stages before_stages = 0u;

   for (uint i = 0u; i < eventCount; i++) {
      if (!(pDependencyInfos[i].dependencyFlags &
            VK_DEPENDENCY_ASYMMETRIC_EVENT_BIT_KHR))
         continue;

      enum mtl_stages before_stages_event = 0u;
      vk_dependency_info_to_mtl(&pDependencyInfos[i], NULL,
                                &before_stages_event,
                                dev->vk.enabled_features.conditionalRendering);
      before_stages |= before_stages_event;
   }

   if (before_stages != 0u)
      kk_cmd_barrier(cmd, MTL_STAGE_DISPATCH, before_stages);
}
