/**
 * @file        filesystem/node.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 *
 * @remarks     Derived from Xenia's xenia/vfs/entry.h and file.h (Ben Vanik, 2020).
 */

#pragma once

#include <atomic>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <rex/filesystem/file_stat.h>
#include <rex/filesystem/file_open.h>
#include <rex/result.h>
#include <rex/types.h>
#include <rex/utility.h>

namespace rex::filesystem {

class Layer;
class Node;
class Provider;
class WildcardMatcher;

[[nodiscard]] bool CanRead(Access access);

[[nodiscard]] bool CanWrite(Access access);

[[nodiscard]] bool CanSetLength(Access access);

[[nodiscard]] bool IsSafeName(std::string_view name);

class NodeStream {
 public:
  virtual ~NodeStream() = default;

  [[nodiscard]] virtual Result<size_t> Read(std::span<u8> buffer, u64 offset) = 0;

  [[nodiscard]] virtual Result<size_t> Write(std::span<const u8> buffer, u64 offset);

  [[nodiscard]] virtual Result<void> SetLength(u64 length);

  [[nodiscard]] virtual Result<void> Flush();

  [[nodiscard]] virtual Result<std::span<const u8>> View();

  [[nodiscard]] virtual std::optional<u64> GetSize() const { return std::nullopt; }

  void SetNode(Node* node) { node_ = node; }

 protected:
  Node* node_ = nullptr;
};

struct Backing {
  u32 layer = 0;
  std::string path;
};

class Node final : public NonCopyable {
  friend class Provider;

 public:
  Node(Provider& provider, Node* parent, std::string path, const FileStat& info,
       std::vector<Backing> backings);

  ~Node();

  [[nodiscard]] Provider& GetProvider() const { return *provider_; }

  [[nodiscard]] Node* GetParent() const { return parent_; }

  [[nodiscard]] const std::string& GetName() const { return info_.name; }

  [[nodiscard]] const std::string& GetPath() const { return info_.path; }

  [[nodiscard]] const std::string& GetAbsolutePath() const { return info_.absolute_path; }

  [[nodiscard]] bool IsDirectory() const {
    return HasFlags(info_.attributes, FileAttributes::kDirectory);
  }

  [[nodiscard]] bool IsReadOnly() const;

  void SetDeleteOnClose(bool delete_on_close);

  [[nodiscard]] u32 GetOpenCount() const { return open_count_; }

  void AddOpen();

  void ReleaseOpen();

  [[nodiscard]] FileStat GetInfo() const;

  [[nodiscard]] const std::vector<Backing>& GetBackings() const { return backings_; }

  [[nodiscard]] u32 GetGeneration() const { return generation_; }

  [[nodiscard]] const std::vector<std::unique_ptr<Node>>& GetChildren() const { return children_; }

  [[nodiscard]] Node* GetChild(std::string_view name);

  [[nodiscard]] Node* ResolvePath(std::string_view path);

  [[nodiscard]] Node* IterateChildren(const WildcardMatcher& matcher, size_t* index);

  Node* AddChild(std::unique_ptr<Node> child);

  void RemoveChild(Node& child);

  [[nodiscard]] Result<Node*> CreateChild(std::string_view name, FileAttributes attributes);

  [[nodiscard]] Result<void> DeleteChild(Node& child);

  [[nodiscard]] Result<void> Delete();

  [[nodiscard]] Result<void> MoveTo(Node& new_parent, std::string_view name, bool replace_existing);

  [[nodiscard]] Result<void> Truncate();

  void Refresh();

  [[nodiscard]] bool HasChildVanished(Node& child);

  [[nodiscard]] Result<std::unique_ptr<NodeStream>> Open(Access access);

  [[nodiscard]] Result<std::unique_ptr<NodeStream>> OpenBacking(Access access, u32* generation);

  [[nodiscard]] Result<void> SetAttributes(FileAttributes attributes);

  [[nodiscard]] Result<void> SetTimes(const FileTimes& times);

  void SetSize(u64 size);

  void GrowSize(u64 size);

 private:
  [[nodiscard]] const Backing* FindBacking(u32 layer) const;

  [[nodiscard]] Result<Backing> EnsureWriteBacking();

  FileStat info_;
  std::vector<std::unique_ptr<Node>> children_;
  std::vector<Backing> backings_;
  std::atomic<u32> generation_{0};
  Provider* provider_;
  Node* parent_;
  u32 open_count_ = 0;
  bool delete_on_close_ = false;
};

}  // namespace rex::filesystem
