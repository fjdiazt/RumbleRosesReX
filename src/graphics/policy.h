#pragma once
#include <filesystem>
#include <string>
#include <cstdint>
#include "rrxx_tuning.h"

namespace rrxx::graphics {
enum class Mode : uint32_t { Off, Dlaa };
enum class Model { None, Fp16, Signed };
struct Request { Mode mode{}; bool nr{}; RRXXTuning tuning{}; };
struct Adapter { uint32_t vendor, device; bool capable; };
struct Inventory { bool base{}, fp16{}, signedModel{}; std::string signedDigest; };
struct Choice { Mode mode; Model model; const char* reason; };
Choice resolve(Request, Adapter, Inventory);
enum class Layout { Addon, Direct };
#ifdef RRXX_DIRECT_D3D12
inline constexpr auto clientLayout=Layout::Direct;
#else
inline constexpr auto clientLayout=Layout::Addon;
#endif
Inventory inspect(const std::filesystem::path& root,Layout layout=Layout::Addon);
bool neuralProduct(const std::filesystem::path& path);
bool validModel(const std::filesystem::path&, Model, const std::string& expected);
std::string digest(const std::filesystem::path& path);
inline constexpr auto fp16Hash = "CDFA6C1EC784867182164C7836F324F087B5C9F374D0C9FE46F54999FEABF3ED";
}
