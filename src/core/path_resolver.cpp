#include "fm2k/core.hpp"

#include <cctype>
#include <filesystem>
#include <vector>

namespace fm2k {

namespace {

bool ascii_iequals(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(a[i])) !=
        std::tolower(static_cast<unsigned char>(b[i]))) {
      return false;
    }
  }
  return true;
}

std::vector<std::string> split_components(std::string_view rel) {
  std::vector<std::string> parts;
  size_t i = 0;
  while (i < rel.size()) {
    while (i < rel.size() && (rel[i] == '/' || rel[i] == '\\')) ++i;
    if (i >= rel.size()) break;
    size_t j = i;
    while (j < rel.size() && rel[j] != '/' && rel[j] != '\\') ++j;
    auto seg = rel.substr(i, j - i);
    if (seg != ".") {
      parts.emplace_back(seg);
    }
    i = j;
  }
  return parts;
}

}  // namespace

PathResolver::PathResolver(std::string root_dir) : root_dir_(std::move(root_dir)) {}

std::optional<std::string> PathResolver::resolve(std::string_view relative_name) const {
  namespace fs = std::filesystem;
  std::error_code ec;
  fs::path cur(root_dir_);
  if (!fs::exists(cur, ec) || !fs::is_directory(cur, ec)) {
    return std::nullopt;
  }

  for (const auto& seg : split_components(relative_name)) {
    fs::path direct = cur / seg;
    if (fs::exists(direct, ec)) {
      cur = std::move(direct);
      continue;
    }
    bool found = false;
    for (const auto& entry : fs::directory_iterator(cur, ec)) {
      if (ec) break;
      if (ascii_iequals(entry.path().filename().string(), seg)) {
        cur = entry.path();
        found = true;
        break;
      }
    }
    if (!found) {
      return std::nullopt;
    }
  }
  return cur.string();
}

std::optional<std::string> PathResolver::resolve_asset(
    std::string_view stem, std::string_view ext) const {
  std::string combined;
  combined.reserve(stem.size() + ext.size() + 1);
  combined.append(stem);
  if (!ext.empty() && ext.front() != '.') {
    combined.push_back('.');
  }
  combined.append(ext);
  return resolve(combined);
}

}  // namespace fm2k
