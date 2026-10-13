#pragma once
// ============================================================
// Arduino の <FS.h> のホスト用スタブ
//
// 音源エンジンは fs::File 経由のSF2読み込み (SF2Parser::parse) も持っているが、
// プラグインでは使わない。ESP32実機と同じく parseFromMemory() の
// ゼロコピー経路だけを使うので、ここはコンパイルを通すための空実装でよい。
// ============================================================
#include <cstddef>
#include <cstdint>

namespace fs {
class File {
public:
    size_t read(uint8_t*, size_t) { return 0; }
    size_t position() const { return 0; }
    bool seek(uint32_t) { return false; }
    size_t size() const { return 0; }
};
}  // namespace fs
