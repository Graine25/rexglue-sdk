/**
 * @file        filesystem/provider_layer.h
 * @brief       An IFileSystemProvider as a read only layer
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <memory>
#include <string_view>
#include <vector>

#include <rex/filesystem/file_system_provider.h>

#include "filesystem/layer.h"

namespace rex::filesystem {

[[nodiscard]] rex::Error ToFileSystemError(const rex::Error& error);

class ProviderLayer final : public Layer {
 public:
  explicit ProviderLayer(std::shared_ptr<IFileSystemProvider> provider);

  [[nodiscard]] bool CanChange() const override { return true; }
  [[nodiscard]] VolumeStat GetVolume() const override;
  [[nodiscard]] Result<LayerEntry> Stat(std::string_view path) override;
  [[nodiscard]] Result<std::vector<LayerEntry>> List(std::string_view path) override;
  [[nodiscard]] Result<std::unique_ptr<NodeStream>> Open(std::string_view path,
                                                         Access access) override;

 private:
  std::shared_ptr<IFileSystemProvider> provider_;
};

}  // namespace rex::filesystem
