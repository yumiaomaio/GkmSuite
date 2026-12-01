#pragma once

#include <string>

struct AVDictionary;

namespace record::encode {

// Preserves source aspect ratio, aligns both sides to even values, and rejects sizes outside 16..8192.
void ResolveOutputSize(
    int srcWidth, int srcHeight, int requestedWidth, int requestedHeight, int& outWidth, int& outHeight
);

int ApplyAvOptionsText(const std::string& text, AVDictionary** dictOut);

} // namespace record::encode
