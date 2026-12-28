/**
 * @file        filesystem/container.h
 * @brief       The container parser behind IContainerImage
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/filesystem/mount.h>
#include <rex/filesystem/stfs.h>
#include <rex/result.h>
#include <rex/types.h>
#include <rex/utility.h>

namespace rex::memory {
class MappedMemory;
}  // namespace rex::memory

namespace rex::filesystem {

[[nodiscard]] Result<XContentPackageHeader> ReadSTFSHeader(std::span<const u8> bytes);

[[nodiscard]] Result<XContentPackageHeader> ReadSTFSHeader(const std::filesystem::path& path);

[[nodiscard]] std::pair<std::filesystem::path, std::filesystem::file_status> FindSource(
    const std::filesystem::path& path);

[[nodiscard]] Result<ProviderType> DetectProviderType(const std::filesystem::path& path);

class Container final : public IContainerImage, public MoveOnly {
 public:
  Container(Container&& other) noexcept;
  Container& operator=(Container&& other) noexcept;
  ~Container() override;

  [[nodiscard]] static Result<Container> Open(const std::filesystem::path& path);

  [[nodiscard]] ContainerType GetType() const override { return type_; }
  [[nodiscard]] const XContentPackageHeader* GetHeader() const override { return header_.get(); }
  [[nodiscard]] const std::filesystem::path& GetPath() const override { return path_; }
  [[nodiscard]] u64 GetTotalSize() const override { return total_size_; }
  [[nodiscard]] std::span<const ContainerNode> GetNodes() const override { return nodes_; }
  [[nodiscard]] const ContainerNode& GetRoot() const override { return nodes_.front(); }
  [[nodiscard]] const ContainerNode* Find(std::string_view path) const override;
  [[nodiscard]] std::string GetNodePath(const ContainerNode& node) const override;
  [[nodiscard]] Result<size_t> Read(const ContainerNode& node, u64 offset,
                                    std::span<u8> buffer) const override;
  [[nodiscard]] std::span<const u8> View(const ContainerNode& node) const override;
  [[nodiscard]] Result<void> Extract(const std::filesystem::path& destination) const override;

 private:
  Container();

  ContainerType type_ = ContainerType::kSTFS;
  std::filesystem::path path_;
  std::unique_ptr<XContentPackageHeader> header_;
  std::vector<std::unique_ptr<memory::MappedMemory>> files_;
  std::vector<ContainerNode> nodes_;
  u64 total_size_ = 0;
};

}  // namespace rex::filesystem
