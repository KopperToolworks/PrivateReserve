#pragma once
#include <map>
#include <string>
#include <vector>
#include <cstring>
#include <stdint.h>

extern std::map<std::string, std::vector<uint8_t>> test_nvs;
class Preferences {
 public:
  bool begin(const char*, bool) { return true; }
  size_t getBytes(const char* key, void* dest, size_t capacity) {
    const auto it = test_nvs.find(key);
    if (it == test_nvs.end() || it->second.size() > capacity) return 0;
    memcpy(dest, it->second.data(), it->second.size());
    return it->second.size();
  }
  size_t putBytes(const char* key, const void* src, size_t size) {
    const auto* data = static_cast<const uint8_t*>(src);
    test_nvs[key] = std::vector<uint8_t>(data, data + size);
    return size;
  }
  bool remove(const char* key) { return test_nvs.erase(key) != 0; }
  bool clear() { test_nvs.clear(); return true; }
};
