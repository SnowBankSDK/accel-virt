// THIS FILE IS GENERATED. DO NOT EDIT.
// Regenerate with: python -m av_codegen.d3d --xml tools/codegen/registry/glmem.toml --out ...

#pragma once

#include <stdint.h>

namespace av::glmemproto {

inline constexpr uint16_t kApi = 3;

inline constexpr uint32_t kCmd_QueryBufferSlicesGL = 0x00038000;
inline constexpr uint32_t kCmd_PlaceBufferSlice = 0x00038001;
inline constexpr uint32_t kCmd_ForgetBufferSlice = 0x00038002;
inline constexpr uint32_t kCmd_WriteBuffer = 0x00038003;
inline constexpr uint32_t kCmd_MarkGlErrors = 0x00038004;
inline constexpr uint32_t kCmd_ErrorsSinceMark = 0x00038005;
inline constexpr uint32_t kCmd_BufferStorageState = 0x00038006;
inline constexpr uint32_t kCmd_PinBuffer = 0x00038007;
inline constexpr uint32_t kCmd_StoreData = 0x00038008;

}  // namespace av::glmemproto
