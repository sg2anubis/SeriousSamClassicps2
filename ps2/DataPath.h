#pragma once

#include <cstddef>
#include <cstring>

inline bool PS2IsDiscPath(const char* path)
{
  return path && std::strncmp(path, "cdrom0:", 7) == 0;
}

inline bool PS2BuildDataPath(const char* executable, const char* relative,
                             char* path, std::size_t size)
{
  const char* root = "mass:/";
  std::size_t rootLength = std::strlen(root);
  if (PS2IsDiscPath(executable)) {
    root = "cdrom0:/";
    rootLength = std::strlen(root);
  } else if (executable) {
    const char* separator = std::strrchr(executable, '/');
    if (!separator) {
      separator = std::strchr(executable, ':');
    }
    if (separator) {
      root = executable;
      rootLength = separator - executable + 1;
    }
  }
  const std::size_t relativeLength = std::strlen(relative);
  if (rootLength >= size || relativeLength >= size - rootLength) {
    return false;
  }
  std::memcpy(path, root, rootLength);
  std::memcpy(path + rootLength, relative, relativeLength + 1);
  return true;
}
