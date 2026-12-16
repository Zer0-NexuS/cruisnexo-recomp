#pragma once
#include <array>
#include <cstdint>
struct NativeAssetIdentity {const char* name;uint64_t bytes;const char* sha256;};
// Cruisn Exotica 2.4, validated against the pinned reconstruction manifest.
inline constexpr std::array<NativeAssetIdentity,4> native_asset_manifest{{
 {"bankeddata.bin",50331648ULL,"c52563cc72334e44dc6fd941161018061b481510113db5e23d6c7c58272ccfb9"},
 {"dcs.bin",12582912ULL,"b58212225cb270b3aa6c662edfe9da8bff3587ce2d0253f7b4dd39ba7d66593b"},
 {"maindata.bin",8388608ULL,"0ceae1c09e36daab4bd4084a3a0f9c0f8f94ae2bdd18f668f5f7be233fe0f1ba"},
 {"reset_ram.bin",1048576ULL,"4a94e69b518cb44ce9b66706e5069fa842066e459fd2bd2bc2f3252d95d0bd51"},
}};
