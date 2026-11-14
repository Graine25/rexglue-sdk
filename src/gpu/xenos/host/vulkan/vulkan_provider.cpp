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
#include <format>
#include <string>
#include <vector>

#include <rex/logging/log_category.h>
#include "gpu/xenos/host/vulkan/vulkan_immediate_drawer.h"
#include "gpu/xenos/host/vulkan/vulkan_presenter.h"
#include "gpu/xenos/host/vulkan/vulkan_provider.h"

namespace rex {
namespace gpu {
namespace vulkan {

std::unique_ptr<VulkanProvider> VulkanProvider::Create(const bool with_gpu_emulation,
                                                       const bool with_presentation,
                                                       const i32 device_index,
                                                       const VulkanSettings& settings) {
  auto provider = std::make_unique<VulkanProvider>(Key{});
  provider->settings_ = &settings;

  provider->vulkan_instance_ = VulkanInstance::Create(with_presentation, settings.validation.Get(),
                                                      settings.log_debug_messages.Get());
  if (!provider->vulkan_instance_) {
    return nullptr;
  }

  std::vector<VkPhysicalDevice> physical_devices;
  provider->vulkan_instance_->EnumeratePhysicalDevices(physical_devices);

  if (physical_devices.empty()) {
    REXUI_WARN("No Vulkan physical devices available");
    return nullptr;
  }

  const VulkanInstance::Functions& ifn = provider->vulkan_instance_->GetFunctions();

  REXUI_WARN(
      "Available Vulkan physical devices (set Config::gpu.vulkan_device to force a "
      "device):");
  for (size_t physical_device_index = 0; physical_device_index < physical_devices.size();
       ++physical_device_index) {
    VkPhysicalDeviceProperties physical_device_properties;
    ifn.vkGetPhysicalDeviceProperties(physical_devices[physical_device_index],
                                      &physical_device_properties);
    REXUI_WARN("* {}: {}", physical_device_index,
               std::string_view{physical_device_properties.deviceName});
  }

  // Why each device is not used, for the message when none is.
  std::vector<std::string> rejections;
  const auto device_name = [&](const VkPhysicalDevice physical_device) {
    VkPhysicalDeviceProperties physical_device_properties;
    ifn.vkGetPhysicalDeviceProperties(physical_device, &physical_device_properties);
    return std::string(physical_device_properties.deviceName);
  };
  const auto try_device = [&](const VkPhysicalDevice physical_device) {
    std::string reason;
    auto device =
        VulkanDevice::CreateIfSupported(provider->vulkan_instance_.get(), physical_device,
                                        with_gpu_emulation, with_presentation, settings, &reason);
    if (!device) {
      rejections.push_back(std::format(
          "{}: {}", device_name(physical_device),
          reason.empty() ? std::string("creating the logical device failed, see the log")
                         : reason));
    }
    return device;
  };

  if (device_index >= 0 && static_cast<u32>(device_index) < physical_devices.size()) {
    provider->vulkan_device_ = try_device(physical_devices[static_cast<size_t>(device_index)]);
  }

  if (!provider->vulkan_device_) {
    std::vector<VkPhysicalDevice> physical_devices_ordered = physical_devices;
    bool prefer_geometry_shader = settings.prefer_geometry_shader.Get();
    bool prefer_fragment_stores = settings.prefer_fragment_stores_and_atomics.Get();
    bool prefer_vertex_stores = settings.prefer_vertex_pipeline_stores_and_atomics.Get();
    bool prefer_fill_mode_non_solid = settings.prefer_fill_mode_non_solid.Get();
    if (with_gpu_emulation && physical_devices.size() > 1 &&
        (prefer_geometry_shader || prefer_fragment_stores || prefer_vertex_stores ||
         prefer_fill_mode_non_solid)) {
      struct PhysicalDeviceScore {
        VkPhysicalDevice physical_device;
        u32 score;
      };
      std::vector<PhysicalDeviceScore> scored_devices;
      scored_devices.reserve(physical_devices.size());
      for (const VkPhysicalDevice physical_device : physical_devices) {
        VkPhysicalDeviceFeatures supported_features = {};
        ifn.vkGetPhysicalDeviceFeatures(physical_device, &supported_features);
        u32 score = 0;
        if (prefer_geometry_shader && supported_features.geometryShader) {
          ++score;
        }
        if (prefer_fragment_stores && supported_features.fragmentStoresAndAtomics) {
          ++score;
        }
        if (prefer_vertex_stores && supported_features.vertexPipelineStoresAndAtomics) {
          ++score;
        }
        if (prefer_fill_mode_non_solid && supported_features.fillModeNonSolid) {
          ++score;
        }
        scored_devices.push_back({physical_device, score});
      }

      std::stable_sort(scored_devices.begin(), scored_devices.end(),
                       [](const PhysicalDeviceScore& a, const PhysicalDeviceScore& b) {
                         return a.score > b.score;
                       });

      if (!scored_devices.empty() && scored_devices.front().score != scored_devices.back().score) {
        physical_devices_ordered.clear();
        physical_devices_ordered.reserve(scored_devices.size());
        for (const PhysicalDeviceScore& scored_device : scored_devices) {
          physical_devices_ordered.push_back(scored_device.physical_device);
        }
      }
    }

    // A device that was tried by index and rejected is tried again below, and listed once.
    rejections.clear();
    for (const VkPhysicalDevice physical_device : physical_devices_ordered) {
      provider->vulkan_device_ = try_device(physical_device);
      if (provider->vulkan_device_) {
        break;
      }
    }

    if (!provider->vulkan_device_) {
      std::string listing;
      for (const std::string& rejection : rejections) {
        listing += std::format("\n  {}", rejection);
      }
      REXUI_WARN("No Vulkan physical device is usable, {} seen:{}", rejections.size(), listing);
      return nullptr;
    }
  }

  if (with_presentation) {
    provider->ui_samplers_ = UISamplerSet::Create(provider->vulkan_device_.get());
    if (!provider->ui_samplers_) {
      return nullptr;
    }
  }

  return provider;
}

std::unique_ptr<Presenter> VulkanProvider::CreatePresenter(
    const XenosGraphicsDriverBase& driver, Presenter::HostGPULossCallback host_gpu_loss_callback) {
  return VulkanPresenter::Create(std::move(host_gpu_loss_callback), driver, *settings_,
                                 GetVulkanDevice(), GetUISamplers());
}

std::unique_ptr<OverlayDrawer> VulkanProvider::CreateImmediateDrawer() {
  return VulkanImmediateDrawer::Create(GetVulkanDevice(), GetUISamplers());
}

}  // namespace vulkan
}  // namespace gpu
}  // namespace rex
