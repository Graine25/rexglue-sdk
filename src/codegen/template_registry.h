/**
 * @file        codegen/template_registry.h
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
#include <string>
#include <string_view>
#include <vector>
#include <stdexcept>

#include <rex/types.h>
#include <rex/utility.h>

namespace rex::codegen {

class TemplateError : public std::runtime_error {
 public:
  TemplateError(const std::string& template_id, const std::string& message,
                const std::string& source = "embedded");

  const std::string& GetTemplateID() const { return template_id_; }
  const std::string& GetSource() const { return source_; }

 private:
  std::string template_id_;
  std::string source_;
};

class TemplateRegistry : public rex::MoveOnly {
 public:
  TemplateRegistry();
  ~TemplateRegistry();

  TemplateRegistry(TemplateRegistry&&) noexcept;
  TemplateRegistry& operator=(TemplateRegistry&&) noexcept;

  void LoadOverrides(const std::filesystem::path& dir);

  std::string Render(const std::string& id, const std::string& json_data);

  std::string RenderString(const std::string& template_content, const std::string& json_data);

  std::vector<std::string> GetRegisteredIDs() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

std::string GetEmbeddedTemplatesHash();

}  // namespace rex::codegen
