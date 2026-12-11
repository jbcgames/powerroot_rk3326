#include "fm2k/formats.hpp"

#include <cstring>
#include <fstream>
#include <vector>

namespace fm2k {

size_t SpriteCache::KeyHash::operator()(const Key& k) const noexcept {
  const size_t h1 = std::hash<std::string>{}(k.path);
  const size_t h2 = std::hash<uint32_t>{}(k.index);
  return h1 ^ (h2 + 0x9E3779B97F4A7C15ULL + (h1 << 6) + (h1 >> 2));
}

void SpriteCache::clear() {
  lru_.clear();
  index_.clear();
  bytes_used_ = 0;
}

const DecodedImage* SpriteCache::get_or_decode(const CommonBank& bank, uint32_t image_index) {
  return get_or_decode_shared(bank, image_index).get();
}

std::shared_ptr<const DecodedImage> SpriteCache::get_or_decode_shared(
    const CommonBank& bank, uint32_t image_index) {
  if (image_index >= bank.images.size()) {
    return nullptr;
  }
  const ImageMeta& meta = bank.images[image_index];
  if (meta.width == 0 || meta.height == 0) {
    return nullptr;
  }

  Key key{bank.source_path, image_index};
  if (auto it = index_.find(key); it != index_.end()) {
    lru_.splice(lru_.begin(), lru_, it->second);
    return it->second->second;
  }

  const size_t pixel_bytes = static_cast<size_t>(meta.width) * static_cast<size_t>(meta.height);
  const size_t pal_bytes = (meta.palette_type == 1) ? 0x400U : 0U;
  const size_t unpacked_size = pixel_bytes + pal_bytes;

  std::ifstream in(bank.source_path, std::ios::binary);
  if (!in) {
    return nullptr;
  }
  in.seekg(static_cast<std::streamoff>(meta.payload_offset), std::ios::beg);
  if (!in) {
    return nullptr;
  }

  std::vector<uint8_t> raw_unpacked;
  if (meta.packed_size != 0) {
    std::vector<uint8_t> packed(meta.packed_size);
    if (!in.read(reinterpret_cast<char*>(packed.data()), static_cast<std::streamsize>(packed.size()))) {
      return nullptr;
    }
    if (!decode_sprite_rle(packed, unpacked_size, raw_unpacked)) {
      return nullptr;
    }
  } else {
    raw_unpacked.resize(unpacked_size);
    if (!in.read(reinterpret_cast<char*>(raw_unpacked.data()),
                 static_cast<std::streamsize>(raw_unpacked.size()))) {
      return nullptr;
    }
  }

  DecodedImage decoded;
  decoded.width = meta.width;
  decoded.height = meta.height;
  decoded.palette_type = meta.palette_type;

  if (meta.palette_type == 1) {
    Palette256 pal{};
    for (size_t i = 0; i < 256; ++i) {
      pal.colors[i] = PaletteEntry{
          raw_unpacked[i * 4 + 0],
          raw_unpacked[i * 4 + 1],
          raw_unpacked[i * 4 + 2],
          raw_unpacked[i * 4 + 3],
      };
    }
    decoded.private_palette = pal;
    decoded.pixels.assign(raw_unpacked.begin() + 0x400, raw_unpacked.end());
  } else {
    decoded.pixels = std::move(raw_unpacked);
  }

  const size_t entry_bytes = decoded.pixels.size() + (decoded.private_palette ? 1024U : 0U);
  while (bytes_used_ + entry_bytes > max_bytes_ && !lru_.empty()) {
    const auto& back = lru_.back();
    const size_t back_bytes =
        back.second->pixels.size() + (back.second->private_palette ? 1024U : 0U);
    bytes_used_ -= back_bytes;
    index_.erase(back.first);
    lru_.pop_back();
  }

  auto sp = std::make_shared<const DecodedImage>(std::move(decoded));
  lru_.emplace_front(std::move(key), sp);
  auto inserted_it = lru_.begin();
  index_.emplace(inserted_it->first, inserted_it);
  bytes_used_ += entry_bytes;
  return sp;
}

}  // namespace fm2k
