/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#include <algorithm>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include <rex/assert.h>
#include <rex/logging/log_category.h>
#include <rex/platform.h>
#include <rex/string/text.h>
#include "gpu/xenos/host/vulkan/vulkan_device.h"
#include "gpu/xenos/host/vulkan/vulkan_objects.h"
#include "gpu/xenos/host/vulkan/vulkan_to_string.h"

namespace rex {
namespace gpu {
namespace vulkan {

template <typename Structure, VkStructureType StructureType>
struct VulkanFeatures {
  Structure supported = objects::BuildStructure<Structure>(StructureType);
  Structure enabled = objects::BuildStructure<Structure>(StructureType);

  void Link(VkPhysicalDeviceFeatures2& supported_features_2,
            VkDeviceCreateInfo& device_create_info) {
    supported.pNext = supported_features_2.pNext;
    supported_features_2.pNext = &supported;
    enabled.pNext = const_cast<void*>(device_create_info.pNext);
    device_create_info.pNext = &enabled;
  }
};

std::unique_ptr<VulkanDevice> VulkanDevice::CreateIfSupported(
    const VulkanInstance* const vulkan_instance, const VkPhysicalDevice physical_device,
    const bool with_gpu_emulation, const bool with_swapchain, const VulkanSettings& settings) {
  REX_ASSERT(vulkan_instance != nullptr);
  REX_ASSERT(physical_device != nullptr);

  const VulkanInstance::Functions& ifn = vulkan_instance->GetFunctions();

  VkPhysicalDeviceProperties properties = {};
  ifn.vkGetPhysicalDeviceProperties(physical_device, &properties);

  const u32 unclamped_api_version = properties.apiVersion;
  if (vulkan_instance->GetAPIVersion() < VK_MAKE_API_VERSION(0, 1, 1, 0)) {
    properties.apiVersion =
        VK_MAKE_API_VERSION(0, 1, 0, VK_API_VERSION_PATCH(properties.apiVersion));
  }

  VkPhysicalDeviceFeatures supported_features = {};
  ifn.vkGetPhysicalDeviceFeatures(physical_device, &supported_features);

  if (with_gpu_emulation) {
    if (!supported_features.independentBlend) {
      REXUI_WARN(
          "Vulkan device '{}' doesn't support the independentBlend feature "
          "required for GPU emulation",
          std::string_view{properties.deviceName});
      return nullptr;
    }
    if (!supported_features.fragmentStoresAndAtomics) {
      REXUI_WARN(
          "Vulkan device '{}' doesn't support fragmentStoresAndAtomics, which "
          "is required for Vulkan GPU emulation parity",
          std::string_view{properties.deviceName});
      return nullptr;
    }
    if (!supported_features.vertexPipelineStoresAndAtomics) {
      REXUI_WARN(
          "Vulkan device '{}' doesn't support vertexPipelineStoresAndAtomics, which "
          "is required for Vulkan GPU emulation parity",
          std::string_view{properties.deviceName});
      return nullptr;
    }
    if (settings.require_geometry_shader.Get() && !supported_features.geometryShader) {
      REXUI_WARN(
          "Vulkan device '{}' doesn't support geometryShader, but "
          "vulkan.require_geometry_shader=true",
          std::string_view{properties.deviceName});
      return nullptr;
    }
    if (settings.require_fill_mode_non_solid.Get() && !supported_features.fillModeNonSolid) {
      REXUI_WARN(
          "Vulkan device '{}' doesn't support fillModeNonSolid, but "
          "vulkan.require_fill_mode_non_solid=true",
          std::string_view{properties.deviceName});
      return nullptr;
    }
  }

  auto device = std::make_unique<VulkanDevice>(Key{}, vulkan_instance, physical_device);
  device->requires_geometry_shader_ = settings.require_geometry_shader.Get();
  device->requires_fill_mode_non_solid_ = settings.require_fill_mode_non_solid.Get();

  const bool get_physical_device_properties2_supported =
      vulkan_instance->GetExtensions().ext_1_1_KHR_get_physical_device_properties2;

  // Name pointers from requested_extensions are used in the enabled extensions vector.
  std::unordered_map<std::string, bool*> requested_extensions;

  const auto request_promoted_extension = [&](const char* const name, u32 const major,
                                              u32 const minor, bool* const supported_ptr) {
    REX_ASSERT(supported_ptr != nullptr);
    if (properties.apiVersion >= VK_MAKE_API_VERSION(0, major, minor, 0)) {
      *supported_ptr = true;
    } else {
      requested_extensions.emplace(name, supported_ptr);
    }
  };

#define REX_VK_STRUCT_EXTENSION(name) \
  requested_extensions.emplace("VK_" #name, &device->extensions_.ext_##name);
#define REX_VK_LOCAL_EXTENSION(name) requested_extensions.emplace("VK_" #name, &ext_##name);
#define REX_VK_STRUCT_PROMOTED_EXTENSION(name, major, minor) \
  request_promoted_extension("VK_" #name, major, minor,      \
                             &device->extensions_.ext_##major##_##minor##_##name);
#define REX_VK_LOCAL_PROMOTED_EXTENSION(name, major, minor) \
  request_promoted_extension("VK_" #name, major, minor, &ext_##major##_##minor##_##name);

  bool ext_KHR_portability_subset = false;
  bool ext_1_2_KHR_driver_properties = false;
  if (get_physical_device_properties2_supported) {
    // Must be enabled when the physical device is a portability subset device.
    REX_VK_LOCAL_EXTENSION(KHR_portability_subset)
    REX_VK_LOCAL_PROMOTED_EXTENSION(KHR_driver_properties, 1, 2)
  }

  REX_VK_STRUCT_PROMOTED_EXTENSION(KHR_dedicated_allocation, 1, 1)
  // Required by VK_KHR_dedicated_allocation and VK_KHR_sampler_ycbcr_conversion.
  REX_VK_STRUCT_PROMOTED_EXTENSION(KHR_get_memory_requirements2, 1, 1)
  // Required by VK_KHR_sampler_ycbcr_conversion.
  REX_VK_STRUCT_PROMOTED_EXTENSION(KHR_bind_memory2, 1, 1)
  if (get_physical_device_properties2_supported) {
    REX_VK_STRUCT_EXTENSION(EXT_memory_budget)
  }
  if (properties.apiVersion >= VK_MAKE_API_VERSION(0, 1, 1, 0)) {
    REX_VK_STRUCT_PROMOTED_EXTENSION(KHR_maintenance4, 1, 3)
    REX_VK_STRUCT_PROMOTED_EXTENSION(KHR_dynamic_rendering, 1, 3)
  }

  if (with_swapchain) {
    REX_VK_STRUCT_EXTENSION(KHR_swapchain)
#if REX_PLATFORM_WIN32
    // Lets swapchains refuse exclusive fullscreen, which corrupts the HDR state of the display.
    REX_VK_STRUCT_EXTENSION(EXT_full_screen_exclusive)
#endif
  }

  bool ext_1_2_KHR_sampler_mirror_clamp_to_edge = false;
  bool ext_1_1_KHR_maintenance1 = false;
  bool ext_1_2_KHR_shader_float_controls = false;
  bool ext_EXT_fragment_shader_interlock = false;
  bool ext_1_3_EXT_shader_demote_to_helper_invocation = false;
  bool ext_1_3_KHR_dynamic_rendering = false;
  bool ext_EXT_non_seamless_cube_map = false;
  bool ext_KHR_fragment_shader_barycentric = false;
  bool ext_NV_fragment_shader_barycentric = false;
  bool ext_1_3_EXT_subgroup_size_control = false;
  if (with_gpu_emulation) {
    REX_VK_LOCAL_PROMOTED_EXTENSION(KHR_sampler_mirror_clamp_to_edge, 1, 2)
    // Required by VK_KHR_sampler_ycbcr_conversion.
    REX_VK_LOCAL_PROMOTED_EXTENSION(KHR_maintenance1, 1, 1)
    REX_VK_STRUCT_EXTENSION(EXT_shader_stencil_export)
    REX_VK_STRUCT_PROMOTED_EXTENSION(KHR_image_format_list, 1, 2)
    if (get_physical_device_properties2_supported) {
      REX_VK_STRUCT_PROMOTED_EXTENSION(KHR_sampler_ycbcr_conversion, 1, 1)
      // Required by VK_KHR_spirv_1_4.
      REX_VK_LOCAL_PROMOTED_EXTENSION(KHR_shader_float_controls, 1, 2)
      REX_VK_LOCAL_EXTENSION(EXT_fragment_shader_interlock)
      REX_VK_LOCAL_PROMOTED_EXTENSION(KHR_dynamic_rendering, 1, 3)
      REX_VK_LOCAL_PROMOTED_EXTENSION(EXT_shader_demote_to_helper_invocation, 1, 3)
      REX_VK_LOCAL_EXTENSION(EXT_non_seamless_cube_map)
      // Barycentric coordinates and per vertex inputs for interpolating in the pixel shader.
      REX_VK_LOCAL_EXTENSION(KHR_fragment_shader_barycentric)
      REX_VK_LOCAL_EXTENSION(NV_fragment_shader_barycentric)
      // Wave64 compute on RDNA, requested per pipeline.
      REX_VK_LOCAL_PROMOTED_EXTENSION(EXT_subgroup_size_control, 1, 3)
      // Required for nonblack YCbCr border color parity with D3D12.
      REX_VK_STRUCT_EXTENSION(EXT_custom_border_color)
      // Required for true null descriptors in bindless texture bindings.
      REX_VK_STRUCT_EXTENSION(EXT_robustness2)
      // Xenos sample positions for 2x and 4x MSAA.
      REX_VK_STRUCT_EXTENSION(EXT_sample_locations)
      // Resetting occlusion queries from the host.
      REX_VK_STRUCT_PROMOTED_EXTENSION(EXT_host_query_reset, 1, 2)
      // Draws predicated on VIZ_QUERY results.
      REX_VK_STRUCT_EXTENSION(EXT_conditional_rendering)
      // Depth bias in constant units on float depth buffers.
      REX_VK_STRUCT_EXTENSION(EXT_depth_bias_control)
      // Driver fault descriptions after a device loss.
      REX_VK_STRUCT_EXTENSION(EXT_device_fault)
      // Guest memory imported as device memory for zero-copy shared memory.
      REX_VK_STRUCT_EXTENSION(EXT_external_memory_host)
    }
    if (properties.apiVersion >= VK_MAKE_API_VERSION(0, 1, 1, 0)) {
      REX_VK_STRUCT_PROMOTED_EXTENSION(KHR_spirv_1_4, 1, 2)
    }
  }

#undef REX_VK_STRUCT_EXTENSION
#undef REX_VK_LOCAL_EXTENSION
#undef REX_VK_STRUCT_PROMOTED_EXTENSION
#undef REX_VK_LOCAL_PROMOTED_EXTENSION

  std::vector<const char*> enabled_extensions;
  {
    u32 supported_extension_count = 0;
    const VkResult get_supported_extension_count_result = ifn.vkEnumerateDeviceExtensionProperties(
        physical_device, nullptr, &supported_extension_count, nullptr);
    if (get_supported_extension_count_result != VK_SUCCESS &&
        get_supported_extension_count_result != VK_INCOMPLETE) {
      REXUI_WARN("Failed to get the Vulkan device '{}' extension count",
                 std::string_view{properties.deviceName});
      return nullptr;
    }
    if (supported_extension_count) {
      std::vector<VkExtensionProperties> supported_extensions(supported_extension_count);
      if (ifn.vkEnumerateDeviceExtensionProperties(physical_device, nullptr,
                                                   &supported_extension_count,
                                                   supported_extensions.data()) != VK_SUCCESS) {
        REXUI_WARN("Failed to get the Vulkan device '{}' extensions",
                   std::string_view{properties.deviceName});
        return nullptr;
      }
      REX_ASSERT(supported_extension_count == supported_extensions.size());
      for (const VkExtensionProperties& supported_extension : supported_extensions) {
        const auto requested_extension_it =
            requested_extensions.find(supported_extension.extensionName);
        if (requested_extension_it == requested_extensions.cend()) {
          continue;
        }
        REX_ASSERT(requested_extension_it->second != nullptr);
        if (!*requested_extension_it->second) {
          enabled_extensions.emplace_back(requested_extension_it->first.c_str());
          *requested_extension_it->second = true;
        }
      }
    }
  }

  if (with_swapchain && !device->extensions_.ext_KHR_swapchain) {
    REXUI_WARN("Vulkan device '{}' doesn't support swapchains",
               std::string_view{properties.deviceName});
    return nullptr;
  }

  auto device_create_info =
      objects::BuildStructure<VkDeviceCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO);

  device_create_info.enabledExtensionCount = static_cast<u32>(enabled_extensions.size());
  device_create_info.ppEnabledExtensionNames = enabled_extensions.data();

  auto properties_2 = objects::BuildStructure<VkPhysicalDeviceProperties2>(
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2);

  auto supported_features_2 = objects::BuildStructure<VkPhysicalDeviceFeatures2>(
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);

  VulkanFeatures<VkPhysicalDeviceVulkan12Features,
                 VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES>
      features_1_2;
  VulkanFeatures<VkPhysicalDeviceVulkan13Features,
                 VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES>
      features_1_3;
  VulkanFeatures<VkPhysicalDevicePortabilitySubsetFeaturesKHR,
                 VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PORTABILITY_SUBSET_FEATURES_KHR>
      features_khr_portability_subset;
  VkPhysicalDeviceDriverPropertiesKHR properties_1_2_khr_driver_properties = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES,
      .pNext = nullptr,
      .driverID = VkDriverId(0),
      .driverName = {},
      .driverInfo = {},
      .conformanceVersion = {}};
  auto properties_1_2_khr_shader_float_controls =
      objects::BuildStructure<VkPhysicalDeviceFloatControlsProperties>(
          VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FLOAT_CONTROLS_PROPERTIES);
  VulkanFeatures<VkPhysicalDeviceFragmentShaderInterlockFeaturesEXT,
                 VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADER_INTERLOCK_FEATURES_EXT>
      features_ext_fragment_shader_interlock;
  VulkanFeatures<VkPhysicalDeviceDynamicRenderingFeaturesKHR,
                 VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES_KHR>
      features_1_3_khr_dynamic_rendering;
  VulkanFeatures<VkPhysicalDeviceShaderDemoteToHelperInvocationFeaturesEXT,
                 VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DEMOTE_TO_HELPER_INVOCATION_FEATURES_EXT>
      features_1_3_ext_shader_demote_to_helper_invocation;
  VulkanFeatures<VkPhysicalDeviceNonSeamlessCubeMapFeaturesEXT,
                 VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_NON_SEAMLESS_CUBE_MAP_FEATURES_EXT>
      features_ext_non_seamless_cube_map;
  VulkanFeatures<VkPhysicalDeviceFragmentShaderBarycentricFeaturesKHR,
                 VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADER_BARYCENTRIC_FEATURES_KHR>
      features_khr_fragment_shader_barycentric;
  VulkanFeatures<VkPhysicalDeviceCustomBorderColorFeaturesEXT,
                 VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT>
      features_ext_custom_border_color;
  auto properties_ext_custom_border_color =
      objects::BuildStructure<VkPhysicalDeviceCustomBorderColorPropertiesEXT>(
          VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_PROPERTIES_EXT);
  VulkanFeatures<VkPhysicalDeviceRobustness2FeaturesEXT,
                 VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT>
      features_ext_robustness2;
  VulkanFeatures<VkPhysicalDeviceHostQueryResetFeatures,
                 VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_QUERY_RESET_FEATURES>
      features_1_2_ext_host_query_reset;
  auto properties_ext_sample_locations =
      objects::BuildStructure<VkPhysicalDeviceSampleLocationsPropertiesEXT>(
          VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLE_LOCATIONS_PROPERTIES_EXT);
  VulkanFeatures<VkPhysicalDeviceConditionalRenderingFeaturesEXT,
                 VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CONDITIONAL_RENDERING_FEATURES_EXT>
      features_ext_conditional_rendering;
  VulkanFeatures<VkPhysicalDeviceDepthBiasControlFeaturesEXT,
                 VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_BIAS_CONTROL_FEATURES_EXT>
      features_ext_depth_bias_control;
  VulkanFeatures<VkPhysicalDeviceFaultFeaturesEXT,
                 VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT>
      features_ext_device_fault;
  auto properties_ext_external_memory_host =
      objects::BuildStructure<VkPhysicalDeviceExternalMemoryHostPropertiesEXT>(
          VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_HOST_PROPERTIES_EXT);
  auto properties_1_3_ext_subgroup_size_control =
      objects::BuildStructure<VkPhysicalDeviceSubgroupSizeControlProperties>(
          VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_PROPERTIES);
  VulkanFeatures<VkPhysicalDeviceSubgroupSizeControlFeatures,
                 VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES>
      features_1_3_ext_subgroup_size_control;

  if (get_physical_device_properties2_supported) {
    if (properties.apiVersion >= VK_MAKE_API_VERSION(0, 1, 2, 0)) {
      features_1_2.Link(supported_features_2, device_create_info);
    } else if (device->extensions_.ext_1_2_EXT_host_query_reset) {
      features_1_2_ext_host_query_reset.Link(supported_features_2, device_create_info);
    }
    if (properties.apiVersion >= VK_MAKE_API_VERSION(0, 1, 3, 0)) {
      features_1_3.Link(supported_features_2, device_create_info);
    } else {
      if (ext_1_3_KHR_dynamic_rendering) {
        features_1_3_khr_dynamic_rendering.Link(supported_features_2, device_create_info);
      }
      if (ext_1_3_EXT_shader_demote_to_helper_invocation) {
        features_1_3_ext_shader_demote_to_helper_invocation.Link(supported_features_2,
                                                                 device_create_info);
      }
    }
    if (ext_KHR_portability_subset) {
      features_khr_portability_subset.Link(supported_features_2, device_create_info);
    }
    if (ext_1_2_KHR_driver_properties) {
      properties_1_2_khr_driver_properties.pNext = properties_2.pNext;
      properties_2.pNext = &properties_1_2_khr_driver_properties;
    }
    if (ext_1_2_KHR_shader_float_controls) {
      properties_1_2_khr_shader_float_controls.pNext = properties_2.pNext;
      properties_2.pNext = &properties_1_2_khr_shader_float_controls;
    }
    if (ext_EXT_fragment_shader_interlock) {
      features_ext_fragment_shader_interlock.Link(supported_features_2, device_create_info);
    }
    if (ext_EXT_non_seamless_cube_map) {
      features_ext_non_seamless_cube_map.Link(supported_features_2, device_create_info);
    }
    // The KHR and NV extensions share the feature structure.
    if (ext_KHR_fragment_shader_barycentric || ext_NV_fragment_shader_barycentric) {
      features_khr_fragment_shader_barycentric.Link(supported_features_2, device_create_info);
    }
    if (device->extensions_.ext_EXT_custom_border_color) {
      features_ext_custom_border_color.Link(supported_features_2, device_create_info);
      properties_ext_custom_border_color.pNext = properties_2.pNext;
      properties_2.pNext = &properties_ext_custom_border_color;
    }
    if (device->extensions_.ext_EXT_robustness2) {
      features_ext_robustness2.Link(supported_features_2, device_create_info);
    }
    if (device->extensions_.ext_EXT_sample_locations) {
      properties_ext_sample_locations.pNext = properties_2.pNext;
      properties_2.pNext = &properties_ext_sample_locations;
    }
    if (device->extensions_.ext_EXT_conditional_rendering) {
      features_ext_conditional_rendering.Link(supported_features_2, device_create_info);
    }
    if (device->extensions_.ext_EXT_depth_bias_control) {
      features_ext_depth_bias_control.Link(supported_features_2, device_create_info);
    }
    if (device->extensions_.ext_EXT_device_fault) {
      features_ext_device_fault.Link(supported_features_2, device_create_info);
    }
    if (device->extensions_.ext_EXT_external_memory_host) {
      properties_ext_external_memory_host.pNext = properties_2.pNext;
      properties_2.pNext = &properties_ext_external_memory_host;
    }
    if (ext_1_3_EXT_subgroup_size_control) {
      properties_1_3_ext_subgroup_size_control.pNext = properties_2.pNext;
      properties_2.pNext = &properties_1_3_ext_subgroup_size_control;
      // The features are in the Vulkan 1.3 structure from 1.3.
      if (properties.apiVersion < VK_MAKE_API_VERSION(0, 1, 3, 0)) {
        features_1_3_ext_subgroup_size_control.Link(supported_features_2, device_create_info);
      }
    }
    ifn.vkGetPhysicalDeviceProperties2(physical_device, &properties_2);
    ifn.vkGetPhysicalDeviceFeatures2(physical_device, &supported_features_2);
    // The fault description needs the deviceFault feature, not just the extension.
    if (device->extensions_.ext_EXT_device_fault &&
        !features_ext_device_fault.supported.deviceFault) {
      device->extensions_.ext_EXT_device_fault = false;
    }
    features_ext_device_fault.enabled.deviceFault = features_ext_device_fault.supported.deviceFault;
  }

  u32 queue_family_count = 0;
  ifn.vkGetPhysicalDeviceQueueFamilyProperties(physical_device, &queue_family_count, nullptr);
  std::vector<VkQueueFamilyProperties> queue_families(queue_family_count);
  ifn.vkGetPhysicalDeviceQueueFamilyProperties(physical_device, &queue_family_count,
                                               queue_families.data());

  device->queue_families_.resize(queue_family_count);

  u32 first_queue_family_graphics_compute_sparse_binding = UINT32_MAX;
  u32 first_queue_family_graphics_compute = UINT32_MAX;
  u32 first_queue_family_sparse_binding = UINT32_MAX;
  u32 first_queue_family_transfer = UINT32_MAX;
  bool has_presentation_queue_family = false;

  for (u32 queue_family_index = 0; queue_family_index < queue_family_count; ++queue_family_index) {
    QueueFamily& queue_family = device->queue_families_[queue_family_index];
    const VkQueueFamilyProperties& queue_family_properties = queue_families[queue_family_index];

    const VkQueueFlags queue_unsupported_flags = ~queue_family_properties.queueFlags;

    if (!(queue_unsupported_flags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT))) {
      first_queue_family_graphics_compute =
          std::min(queue_family_index, first_queue_family_graphics_compute);
    }

    // A transfer only family is the copy engine, which resolve readback copies use.
    if (with_gpu_emulation && !(queue_unsupported_flags & VK_QUEUE_TRANSFER_BIT) &&
        (queue_unsupported_flags & VK_QUEUE_GRAPHICS_BIT) &&
        (queue_unsupported_flags & VK_QUEUE_COMPUTE_BIT)) {
      first_queue_family_transfer = std::min(queue_family_index, first_queue_family_transfer);
    }

    if (with_gpu_emulation && supported_features.sparseBinding &&
        !(queue_unsupported_flags & VK_QUEUE_SPARSE_BINDING_BIT)) {
      first_queue_family_sparse_binding =
          std::min(queue_family_index, first_queue_family_sparse_binding);
      if (!(queue_unsupported_flags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT))) {
        first_queue_family_graphics_compute_sparse_binding =
            std::min(queue_family_index, first_queue_family_graphics_compute_sparse_binding);
      }
    }

    if (with_swapchain) {
#if REX_PLATFORM_WIN32
      queue_family.may_support_presentation =
          vulkan_instance->GetExtensions().ext_KHR_win32_surface &&
          ifn.vkGetPhysicalDeviceWin32PresentationSupportKHR(physical_device, queue_family_index);
#else
      queue_family.may_support_presentation = true;
#endif
      if (queue_family.may_support_presentation) {
        queue_family.queues.resize(std::max(static_cast<size_t>(1), queue_family.queues.size()));
        has_presentation_queue_family = true;
      }
    }
  }

  if (first_queue_family_graphics_compute == UINT32_MAX) {
    REXUI_WARN(
        "Vulkan device '{}' doesn't provide a graphics and compute queue "
        "family",
        std::string_view{properties.deviceName});
    return nullptr;
  }

  if (with_swapchain && !has_presentation_queue_family) {
    REXUI_WARN(
        "Vulkan device '{}' doesn't provide a queue family that supports "
        "presentation",
        std::string_view{properties.deviceName});
    return nullptr;
  }

  if (first_queue_family_sparse_binding == UINT32_MAX) {
    supported_features.sparseBinding = VK_FALSE;
  }
  if (!supported_features.sparseBinding) {
    supported_features.sparseResidencyBuffer = VK_FALSE;
    supported_features.sparseResidencyImage2D = VK_FALSE;
    supported_features.sparseResidencyImage3D = VK_FALSE;
    supported_features.sparseResidency2Samples = VK_FALSE;
    supported_features.sparseResidency4Samples = VK_FALSE;
    supported_features.sparseResidency8Samples = VK_FALSE;
    supported_features.sparseResidency16Samples = VK_FALSE;
    supported_features.sparseResidencyAliased = VK_FALSE;
  }

  if (first_queue_family_graphics_compute_sparse_binding != UINT32_MAX) {
    device->queue_family_graphics_compute_ = first_queue_family_graphics_compute_sparse_binding;
    device->queue_family_sparse_binding_ = first_queue_family_graphics_compute_sparse_binding;
  } else {
    device->queue_family_graphics_compute_ = first_queue_family_graphics_compute;
    device->queue_family_sparse_binding_ = first_queue_family_sparse_binding;
  }

  device->queue_families_[device->queue_family_graphics_compute_].queues.resize(
      std::max(static_cast<size_t>(1),
               device->queue_families_[device->queue_family_graphics_compute_].queues.size()));
  if (device->queue_family_sparse_binding_ != UINT32_MAX) {
    device->queue_families_[device->queue_family_sparse_binding_].queues.resize(
        std::max(static_cast<size_t>(1),
                 device->queue_families_[device->queue_family_sparse_binding_].queues.size()));
  }

  device->queue_family_transfer_ = first_queue_family_transfer;
  if (device->queue_family_transfer_ != UINT32_MAX) {
    device->queue_families_[device->queue_family_transfer_].queues.resize(
        std::max(static_cast<size_t>(1),
                 device->queue_families_[device->queue_family_transfer_].queues.size()));
  }

  size_t max_enabled_queues_per_family = 0;
  for (const QueueFamily& queue_family : device->queue_families_) {
    max_enabled_queues_per_family =
        std::max(queue_family.queues.size(), max_enabled_queues_per_family);
  }
  const std::vector<f32> queue_priorities(max_enabled_queues_per_family, 1.0f);
  std::vector<VkDeviceQueueCreateInfo> queue_create_infos;
  for (size_t queue_family_index = 0; queue_family_index < device->queue_families_.size();
       ++queue_family_index) {
    const QueueFamily& queue_family = device->queue_families_[queue_family_index];
    if (queue_family.queues.empty()) {
      continue;
    }
    VkDeviceQueueCreateInfo& queue_create_info = queue_create_infos.emplace_back();
    queue_create_info.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queue_create_info.pNext = nullptr;
    queue_create_info.flags = 0;
    queue_create_info.queueFamilyIndex = static_cast<u32>(queue_family_index);
    queue_create_info.queueCount = static_cast<u32>(queue_family.queues.size());
    queue_create_info.pQueuePriorities = queue_priorities.data();
  }
  device_create_info.queueCreateInfoCount = static_cast<u32>(queue_create_infos.size());
  device_create_info.pQueueCreateInfos = queue_create_infos.data();

  // Only used features are enabled, as drivers may take faster paths with others disabled.
  device->properties_.apiVersion = properties.apiVersion;
  device->properties_.driverVersion = properties.driverVersion;
  device->properties_.vendorID = properties.vendorID;
  device->properties_.deviceID = properties.deviceID;
  rex::string::CopyTruncating(device->properties_.deviceName, properties.deviceName,
                              sizeof(device->properties_.deviceName));

  REXUI_INFO(
      "Vulkan device '{}': API {}.{}.{}, vendor 0x{:04X}, device 0x{:04X}, "
      "driver version 0x{:X}",
      std::string_view{properties.deviceName}, VK_VERSION_MAJOR(properties.apiVersion),
      VK_VERSION_MINOR(properties.apiVersion), VK_VERSION_PATCH(properties.apiVersion),
      properties.vendorID, properties.deviceID, properties.driverVersion);
  if (unclamped_api_version != properties.apiVersion) {
    REXUI_INFO(
        "Device supports Vulkan API {}.{}.{}, but the used version is limited "
        "by the instance",
        VK_VERSION_MAJOR(unclamped_api_version), VK_VERSION_MINOR(unclamped_api_version),
        VK_VERSION_PATCH(unclamped_api_version));
  }

  REXUI_DEBUG("Enabled Vulkan device extensions:");
  for (u32 enabled_extension_index = 0;
       enabled_extension_index < device_create_info.enabledExtensionCount;
       ++enabled_extension_index) {
    REXUI_DEBUG("* {}", device_create_info.ppEnabledExtensionNames[enabled_extension_index]);
  }

  REXUI_DEBUG("Vulkan device properties and enabled features:");

  VkPhysicalDeviceFeatures enabled_features = {};
  device_create_info.pEnabledFeatures = &enabled_features;

#define REX_VK_LIMIT(name)                           \
  device->properties_.name = properties.limits.name; \
  REXUI_DEBUG("* " #name ": {}", properties.limits.name);
#define REX_VK_ENUM_LIMIT(name, type)                \
  device->properties_.name = properties.limits.name; \
  REXUI_DEBUG("* " #name ": {}", vk::to_string(static_cast<vk::type>(properties.limits.name)));
#define REX_VK_FEATURE(name)                          \
  enabled_features.name = supported_features.name;    \
  device->properties_.name = supported_features.name; \
  if (supported_features.name) {                      \
    REXUI_DEBUG("* " #name);                          \
  }
#define REX_VK_PROPERTY_2(structure, name)     \
  device->properties_.name = (structure).name; \
  REXUI_DEBUG("* " #name ": {}", (structure).name);
#define REX_VK_ENUM_PROPERTY_2(structure, name, type) \
  device->properties_.name = (structure).name;        \
  REXUI_DEBUG("* " #name ": {}", vk::to_string(static_cast<vk::type>((structure).name)));
#define REX_VK_FEATURE_2(structure, name)                \
  (structure).enabled.name = (structure).supported.name; \
  device->properties_.name = (structure).supported.name; \
  if ((structure).supported.name) {                      \
    REXUI_DEBUG("* " #name);                             \
  }
#define REX_VK_FEATURE_IMPLIED(name) \
  device->properties_.name = true;   \
  REXUI_DEBUG("* " #name);

  if (ext_1_2_KHR_driver_properties) {
    REX_VK_ENUM_PROPERTY_2(properties_1_2_khr_driver_properties, driverID, DriverId);
    REXUI_DEBUG("* driverName: {}", properties_1_2_khr_driver_properties.driverName);
    if (properties_1_2_khr_driver_properties.driverInfo[0]) {
      REXUI_DEBUG("* driverInfo: {}", properties_1_2_khr_driver_properties.driverInfo);
    }
    REXUI_DEBUG("* conformanceVersion: {}.{}.{}.{}",
                properties_1_2_khr_driver_properties.conformanceVersion.major,
                properties_1_2_khr_driver_properties.conformanceVersion.minor,
                properties_1_2_khr_driver_properties.conformanceVersion.subminor,
                properties_1_2_khr_driver_properties.conformanceVersion.patch);
  }

  REX_VK_LIMIT(maxImageDimension2D)
  REX_VK_LIMIT(maxImageDimension3D)
  REX_VK_LIMIT(maxImageDimensionCube)
  REX_VK_LIMIT(maxImageArrayLayers)
  REX_VK_LIMIT(maxStorageBufferRange)
  REX_VK_LIMIT(maxSamplerAllocationCount)
  REX_VK_LIMIT(maxPerStageDescriptorSamplers)
  REX_VK_LIMIT(maxPerStageDescriptorStorageBuffers)
  REX_VK_LIMIT(maxPerStageDescriptorSampledImages)
  REX_VK_LIMIT(maxPerStageResources)
  REX_VK_LIMIT(maxVertexOutputComponents)
  REX_VK_LIMIT(maxTessellationEvaluationOutputComponents)
  REX_VK_LIMIT(maxGeometryInputComponents)
  REX_VK_LIMIT(maxGeometryOutputComponents)
  REX_VK_LIMIT(maxFragmentInputComponents)
  REX_VK_LIMIT(maxFragmentCombinedOutputResources)
  REX_VK_LIMIT(maxSamplerAnisotropy)
  REX_VK_LIMIT(timestampPeriod)
  REX_VK_LIMIT(maxViewportDimensions[0])
  REX_VK_LIMIT(maxViewportDimensions[1])
  REX_VK_LIMIT(minUniformBufferOffsetAlignment)
  REX_VK_LIMIT(minStorageBufferOffsetAlignment)
  REX_VK_LIMIT(maxFramebufferWidth)
  REX_VK_LIMIT(maxFramebufferHeight)
  REX_VK_ENUM_LIMIT(framebufferColorSampleCounts, SampleCountFlags)
  REX_VK_ENUM_LIMIT(framebufferDepthSampleCounts, SampleCountFlags)
  REX_VK_ENUM_LIMIT(framebufferStencilSampleCounts, SampleCountFlags)
  REX_VK_ENUM_LIMIT(framebufferNoAttachmentsSampleCounts, SampleCountFlags)
  REX_VK_ENUM_LIMIT(sampledImageColorSampleCounts, SampleCountFlags)
  REX_VK_ENUM_LIMIT(sampledImageIntegerSampleCounts, SampleCountFlags)
  REX_VK_ENUM_LIMIT(sampledImageDepthSampleCounts, SampleCountFlags)
  REX_VK_ENUM_LIMIT(sampledImageStencilSampleCounts, SampleCountFlags)
  REX_VK_LIMIT(standardSampleLocations)
  REX_VK_LIMIT(optimalBufferCopyOffsetAlignment)
  REX_VK_LIMIT(optimalBufferCopyRowPitchAlignment)
  REX_VK_LIMIT(nonCoherentAtomSize)

  if (with_gpu_emulation) {
    REX_VK_FEATURE(robustBufferAccess)
    REX_VK_FEATURE(fullDrawIndexUint32)
    REX_VK_FEATURE(independentBlend)
    REX_VK_FEATURE(geometryShader)
    REX_VK_FEATURE(tessellationShader)
    REX_VK_FEATURE(sampleRateShading)
    REX_VK_FEATURE(depthClamp)
    REX_VK_FEATURE(fillModeNonSolid)
    REX_VK_FEATURE(samplerAnisotropy)
    REX_VK_FEATURE(occlusionQueryPrecise)
    REX_VK_FEATURE(vertexPipelineStoresAndAtomics)
    REX_VK_FEATURE(fragmentStoresAndAtomics)
    REX_VK_FEATURE(shaderClipDistance)
    REX_VK_FEATURE(shaderCullDistance)
    REX_VK_FEATURE(sparseBinding)
    REX_VK_FEATURE(sparseResidencyBuffer)
  }

  if (properties.apiVersion >= VK_MAKE_API_VERSION(0, 1, 2, 0)) {
    if (with_gpu_emulation) {
      REX_VK_FEATURE_2(features_1_2, samplerMirrorClampToEdge);
      REX_VK_FEATURE_2(features_1_2, uniformBufferStandardLayout);
      REX_VK_FEATURE_2(features_1_2, scalarBlockLayout);
      REX_VK_FEATURE_2(features_1_2, hostQueryReset);
    }
  } else {
    if (ext_1_2_KHR_sampler_mirror_clamp_to_edge) {
      REX_VK_FEATURE_IMPLIED(samplerMirrorClampToEdge)
    }
    if (device->extensions_.ext_1_2_EXT_host_query_reset && with_gpu_emulation) {
      REX_VK_FEATURE_2(features_1_2_ext_host_query_reset, hostQueryReset);
    }
  }

  if (properties.apiVersion >= VK_MAKE_API_VERSION(0, 1, 3, 0)) {
    if (with_gpu_emulation) {
      REX_VK_FEATURE_2(features_1_3, shaderDemoteToHelperInvocation);
      REX_VK_FEATURE_2(features_1_3, dynamicRendering);
    }
  } else {
    if (ext_1_3_KHR_dynamic_rendering) {
      if (with_gpu_emulation) {
        REX_VK_FEATURE_2(features_1_3_khr_dynamic_rendering, dynamicRendering);
      }
    }
    if (ext_1_3_EXT_shader_demote_to_helper_invocation) {
      if (with_gpu_emulation) {
        REX_VK_FEATURE_2(features_1_3_ext_shader_demote_to_helper_invocation,
                         shaderDemoteToHelperInvocation);
      }
    }
  }

  if (ext_KHR_portability_subset) {
    if (with_gpu_emulation) {
      REX_VK_FEATURE_2(features_khr_portability_subset, constantAlphaColorBlendFactors)
      REX_VK_FEATURE_2(features_khr_portability_subset, imageViewFormatReinterpretation)
      REX_VK_FEATURE_2(features_khr_portability_subset, imageViewFormatSwizzle)
      REX_VK_FEATURE_2(features_khr_portability_subset, pointPolygons)
      REX_VK_FEATURE_2(features_khr_portability_subset, separateStencilMaskRef)
      REX_VK_FEATURE_2(features_khr_portability_subset, shaderSampleRateInterpolationFunctions)
      REX_VK_FEATURE_2(features_khr_portability_subset, triangleFans)
    }
  } else {
    REX_VK_FEATURE_IMPLIED(constantAlphaColorBlendFactors)
    REX_VK_FEATURE_IMPLIED(imageViewFormatReinterpretation)
    REX_VK_FEATURE_IMPLIED(imageViewFormatSwizzle)
    REX_VK_FEATURE_IMPLIED(pointPolygons)
    REX_VK_FEATURE_IMPLIED(separateStencilMaskRef)
    REX_VK_FEATURE_IMPLIED(shaderSampleRateInterpolationFunctions)
    REX_VK_FEATURE_IMPLIED(triangleFans)
  }

  if (ext_1_2_KHR_shader_float_controls) {
    REX_VK_PROPERTY_2(properties_1_2_khr_shader_float_controls,
                      shaderSignedZeroInfNanPreserveFloat32);
    REX_VK_PROPERTY_2(properties_1_2_khr_shader_float_controls, shaderDenormFlushToZeroFloat32);
    REX_VK_PROPERTY_2(properties_1_2_khr_shader_float_controls, shaderRoundingModeRTEFloat32);
    REX_VK_PROPERTY_2(properties_1_2_khr_shader_float_controls, shaderRoundingModeRTZFloat32);
  }

  if (ext_EXT_fragment_shader_interlock) {
    if (with_gpu_emulation) {
      REX_VK_FEATURE_2(features_ext_fragment_shader_interlock, fragmentShaderSampleInterlock)
      REX_VK_FEATURE_2(features_ext_fragment_shader_interlock, fragmentShaderPixelInterlock)
    }
  }

  if (ext_EXT_non_seamless_cube_map) {
    if (with_gpu_emulation) {
      REX_VK_FEATURE_2(features_ext_non_seamless_cube_map, nonSeamlessCubeMap)
    }
  }

  // MoltenVK advertises fragment shader barycentrics, but SPIRV-Cross cannot translate the per
  // vertex inputs to MSL, so the pipelines would fail to compile.
  if ((ext_KHR_fragment_shader_barycentric || ext_NV_fragment_shader_barycentric) &&
      device->properties_.driverID != VK_DRIVER_ID_MOLTENVK) {
    if (with_gpu_emulation) {
      REX_VK_FEATURE_2(features_khr_fragment_shader_barycentric, fragmentShaderBarycentric)
    }
  }

  if (device->extensions_.ext_EXT_custom_border_color) {
    if (with_gpu_emulation) {
      REX_VK_FEATURE_2(features_ext_custom_border_color, customBorderColors)
      REX_VK_FEATURE_2(features_ext_custom_border_color, customBorderColorWithoutFormat)
    }
    REX_VK_PROPERTY_2(properties_ext_custom_border_color, maxCustomBorderColorSamplers)
  }

  if (device->extensions_.ext_EXT_robustness2) {
    if (with_gpu_emulation) {
      REX_VK_FEATURE_2(features_ext_robustness2, nullDescriptor)
    }
  }

  if (device->extensions_.ext_EXT_sample_locations) {
    REX_VK_ENUM_PROPERTY_2(properties_ext_sample_locations, sampleLocationSampleCounts,
                           SampleCountFlags)
    REX_VK_PROPERTY_2(properties_ext_sample_locations, variableSampleLocations)
  }

  if (device->extensions_.ext_EXT_conditional_rendering) {
    if (with_gpu_emulation) {
      REX_VK_FEATURE_2(features_ext_conditional_rendering, conditionalRendering)
    }
  }

  if (device->extensions_.ext_EXT_depth_bias_control) {
    if (with_gpu_emulation) {
      REX_VK_FEATURE_2(features_ext_depth_bias_control, depthBiasControl)
      REX_VK_FEATURE_2(features_ext_depth_bias_control,
                       leastRepresentableValueForceUnormRepresentation)
      REX_VK_FEATURE_2(features_ext_depth_bias_control, depthBiasExact)
    }
  }

  if (device->extensions_.ext_EXT_external_memory_host) {
    REX_VK_PROPERTY_2(properties_ext_external_memory_host, minImportedHostPointerAlignment)
  }

  if (ext_1_3_EXT_subgroup_size_control && with_gpu_emulation) {
    REX_VK_PROPERTY_2(properties_1_3_ext_subgroup_size_control, minSubgroupSize)
    REX_VK_PROPERTY_2(properties_1_3_ext_subgroup_size_control, maxSubgroupSize)
    REX_VK_PROPERTY_2(properties_1_3_ext_subgroup_size_control, requiredSubgroupSizeStages)
    if (properties.apiVersion >= VK_MAKE_API_VERSION(0, 1, 3, 0)) {
      REX_VK_FEATURE_2(features_1_3, subgroupSizeControl)
      REX_VK_FEATURE_2(features_1_3, computeFullSubgroups)
    } else {
      REX_VK_FEATURE_2(features_1_3_ext_subgroup_size_control, subgroupSizeControl)
      REX_VK_FEATURE_2(features_1_3_ext_subgroup_size_control, computeFullSubgroups)
    }
  }

#undef REX_VK_LIMIT
#undef REX_VK_ENUM_LIMIT
#undef REX_VK_FEATURE
#undef REX_VK_PROPERTY_2
#undef REX_VK_ENUM_PROPERTY_2
#undef REX_VK_FEATURE_2

  const VkResult device_create_result =
      ifn.vkCreateDevice(physical_device, &device_create_info, nullptr, &device->device_);
  if (device_create_result != VK_SUCCESS) {
    REXUI_FAIL(nullptr,
               "Failed to create a Vulkan logical device from the physical device "
               "'{}': {}",
               std::string_view{properties.deviceName},
               vk::to_string(static_cast<vk::Result>(device_create_result)));
  }

  bool functions_loaded = true;

  Functions& dfn = device->functions_;

#define REX_VK_FUNCTION(name)                                   \
  functions_loaded &= (dfn.name = reinterpret_cast<PFN_##name>( \
                           ifn.vkGetDeviceProcAddr(device->device_, #name))) != nullptr;

#include "gpu/xenos/host/vulkan/functions/device_1_0.inc"

  // Promoted functions load by their core names when the device supports that core version.
#define REX_VK_FUNCTION_PROMOTED(extension_name, core_name)               \
  functions_loaded &= (dfn.core_name = reinterpret_cast<PFN_##core_name>( \
                           ifn.vkGetDeviceProcAddr(device->device_, #core_name))) != nullptr;
  if (properties.apiVersion >= VK_MAKE_API_VERSION(0, 1, 1, 0)) {
#include "gpu/xenos/host/vulkan/functions/device_1_1_khr_bind_memory2.inc"
#include "gpu/xenos/host/vulkan/functions/device_1_1_khr_get_memory_requirements2.inc"
  }
  if (properties.apiVersion >= VK_MAKE_API_VERSION(0, 1, 2, 0)) {
#include "gpu/xenos/host/vulkan/functions/device_1_2_ext_host_query_reset.inc"
  }
  if (properties.apiVersion >= VK_MAKE_API_VERSION(0, 1, 3, 0)) {
#include "gpu/xenos/host/vulkan/functions/device_1_3_khr_dynamic_rendering.inc"
#include "gpu/xenos/host/vulkan/functions/device_1_3_khr_maintenance4.inc"
  }
#undef REX_VK_FUNCTION_PROMOTED

  // Below that core version they load by their extension names.
#define REX_VK_FUNCTION_PROMOTED(extension_name, core_name)               \
  functions_loaded &= (dfn.core_name = reinterpret_cast<PFN_##core_name>( \
                           ifn.vkGetDeviceProcAddr(device->device_, #extension_name))) != nullptr;
  if (properties.apiVersion < VK_MAKE_API_VERSION(0, 1, 1, 0)) {
    if (device->extensions_.ext_1_1_KHR_get_memory_requirements2) {
#include "gpu/xenos/host/vulkan/functions/device_1_1_khr_get_memory_requirements2.inc"
    }
    if (device->extensions_.ext_1_1_KHR_bind_memory2) {
#include "gpu/xenos/host/vulkan/functions/device_1_1_khr_bind_memory2.inc"
    }
  }
  if (properties.apiVersion < VK_MAKE_API_VERSION(0, 1, 3, 0)) {
    if (device->extensions_.ext_1_3_KHR_dynamic_rendering) {
#include "gpu/xenos/host/vulkan/functions/device_1_3_khr_dynamic_rendering.inc"
    }
    if (device->extensions_.ext_1_3_KHR_maintenance4) {
#include "gpu/xenos/host/vulkan/functions/device_1_3_khr_maintenance4.inc"
    }
  }
  if (device->extensions_.ext_KHR_swapchain) {
#include "gpu/xenos/host/vulkan/functions/device_khr_swapchain.inc"
  }
  if (properties.apiVersion < VK_MAKE_API_VERSION(0, 1, 2, 0) &&
      device->extensions_.ext_1_2_EXT_host_query_reset) {
#include "gpu/xenos/host/vulkan/functions/device_1_2_ext_host_query_reset.inc"
  }
  if (device->extensions_.ext_EXT_conditional_rendering) {
#include "gpu/xenos/host/vulkan/functions/device_ext_conditional_rendering.inc"
  }
  if (device->extensions_.ext_EXT_depth_bias_control) {
#include "gpu/xenos/host/vulkan/functions/device_ext_depth_bias_control.inc"
  }
#undef REX_VK_FUNCTION_PROMOTED

#undef REX_VK_FUNCTION

  // Optional functions, whose absence disables what needs them rather than the device.
  if (device->extensions_.ext_EXT_device_fault) {
    device->vkGetDeviceFaultInfoEXT_ = reinterpret_cast<PFN_vkGetDeviceFaultInfoEXT>(
        ifn.vkGetDeviceProcAddr(device->device_, "vkGetDeviceFaultInfoEXT"));
    if (!device->vkGetDeviceFaultInfoEXT_) {
      device->extensions_.ext_EXT_device_fault = false;
    }
  }
  if (device->extensions_.ext_EXT_external_memory_host) {
    device->vkGetMemoryHostPointerPropertiesEXT_ =
        reinterpret_cast<PFN_vkGetMemoryHostPointerPropertiesEXT>(
            ifn.vkGetDeviceProcAddr(device->device_, "vkGetMemoryHostPointerPropertiesEXT"));
    if (!device->vkGetMemoryHostPointerPropertiesEXT_) {
      device->extensions_.ext_EXT_external_memory_host = false;
    }
  }

  if (!functions_loaded) {
    REXUI_FAIL(nullptr, "Failed to get all Vulkan device function pointers for '{}'",
               std::string_view{properties.deviceName});
  }

  for (size_t queue_family_index = 0; queue_family_index < device->queue_families_.size();
       ++queue_family_index) {
    QueueFamily& queue_family = device->queue_families_[queue_family_index];
    for (size_t queue_index = 0; queue_index < queue_family.queues.size(); ++queue_index) {
      VkQueue queue;
      dfn.vkGetDeviceQueue(device->device_, static_cast<u32>(queue_family_index),
                           static_cast<u32>(queue_index), &queue);
      queue_family.queues[queue_index] = std::make_unique<Queue>(queue);
    }
  }

  VkPhysicalDeviceMemoryProperties memory_properties;
  ifn.vkGetPhysicalDeviceMemoryProperties(physical_device, &memory_properties);
  for (u32 memory_type_index = 0; memory_type_index < memory_properties.memoryTypeCount;
       ++memory_type_index) {
    const u32 memory_type_bit = static_cast<u32>(1) << memory_type_index;
    const VkMemoryPropertyFlags memory_type_flags =
        memory_properties.memoryTypes[memory_type_index].propertyFlags;
    if (memory_type_flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) {
      device->memory_types_.device_local |= memory_type_bit;
    }
    if (memory_type_flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) {
      device->memory_types_.host_visible |= memory_type_bit;
    }
    if (memory_type_flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) {
      device->memory_types_.host_coherent |= memory_type_bit;
    }
    if (memory_type_flags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) {
      device->memory_types_.host_cached |= memory_type_bit;
    }
  }

  return device;
}

void VulkanDevice::LogFaultInfo() {
  if (!extensions_.ext_EXT_device_fault || !vkGetDeviceFaultInfoEXT_) {
    return;
  }
  if (fault_info_logged_.test_and_set(std::memory_order_acq_rel)) {
    return;
  }
  auto counts =
      objects::BuildStructure<VkDeviceFaultCountsEXT>(VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT);
  if (vkGetDeviceFaultInfoEXT_(device_, &counts, nullptr) != VK_SUCCESS) {
    REXUI_ERROR("VK_EXT_device_fault: failed to query the fault info counts");
    return;
  }
  std::vector<VkDeviceFaultAddressInfoEXT> address_infos(counts.addressInfoCount);
  std::vector<VkDeviceFaultVendorInfoEXT> vendor_infos(counts.vendorInfoCount);
  auto info =
      objects::BuildStructure<VkDeviceFaultInfoEXT>(VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT);
  info.pAddressInfos = address_infos.empty() ? nullptr : address_infos.data();
  info.pVendorInfos = vendor_infos.empty() ? nullptr : vendor_infos.data();
  // The vendor binary has nowhere to go.
  counts.vendorBinarySize = 0;
  if (vkGetDeviceFaultInfoEXT_(device_, &counts, &info) != VK_SUCCESS) {
    REXUI_ERROR("VK_EXT_device_fault: failed to query the fault info");
    return;
  }
  REXUI_ERROR("VK_EXT_device_fault: \"{}\", {} addresses, {} vendor codes",
              std::string_view{info.description}, counts.addressInfoCount, counts.vendorInfoCount);
  for (const VkDeviceFaultAddressInfoEXT& address_info : address_infos) {
    const char* type_name = "unknown";
    switch (address_info.addressType) {
      case VK_DEVICE_FAULT_ADDRESS_TYPE_NONE_EXT:
        type_name = "none";
        break;
      case VK_DEVICE_FAULT_ADDRESS_TYPE_READ_INVALID_EXT:
        type_name = "read invalid";
        break;
      case VK_DEVICE_FAULT_ADDRESS_TYPE_WRITE_INVALID_EXT:
        type_name = "write invalid";
        break;
      case VK_DEVICE_FAULT_ADDRESS_TYPE_EXECUTE_INVALID_EXT:
        type_name = "execute invalid";
        break;
      case VK_DEVICE_FAULT_ADDRESS_TYPE_INSTRUCTION_POINTER_UNKNOWN_EXT:
        type_name = "instruction pointer unknown";
        break;
      case VK_DEVICE_FAULT_ADDRESS_TYPE_INSTRUCTION_POINTER_INVALID_EXT:
        type_name = "instruction pointer invalid";
        break;
      case VK_DEVICE_FAULT_ADDRESS_TYPE_INSTRUCTION_POINTER_FAULT_EXT:
        type_name = "instruction pointer fault";
        break;
      default:
        break;
    }
    REXUI_ERROR("  fault address 0x{:016X} (precision 0x{:X}), {}", address_info.reportedAddress,
                address_info.addressPrecision, type_name);
  }
  for (const VkDeviceFaultVendorInfoEXT& vendor_info : vendor_infos) {
    REXUI_ERROR("  vendor code {}, fault 0x{:016X}, \"{}\"", vendor_info.vendorFaultCode,
                vendor_info.vendorFaultData, std::string_view{vendor_info.description});
  }
}

VulkanDevice::~VulkanDevice() {
  if (device_) {
    vulkan_instance_->GetFunctions().vkDestroyDevice(device_, nullptr);
  }
}

VulkanDevice::VulkanDevice(Key, const VulkanInstance* const vulkan_instance,
                           const VkPhysicalDevice physical_device)
    : vulkan_instance_(vulkan_instance), physical_device_(physical_device) {
  REX_ASSERT(vulkan_instance != nullptr);
  REX_ASSERT(physical_device != nullptr);
}

}  // namespace vulkan
}  // namespace gpu
}  // namespace rex
