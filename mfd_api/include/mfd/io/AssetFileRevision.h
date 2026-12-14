/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string_view>

namespace mfd
{
/** @brief Content comparison limit for authored file revisions. */
constexpr std::uintmax_t kMaxAssetFingerprintBytes = 4U * 1024U * 1024U;

/** @brief Metadata and optional content fingerprint of bytes actually loaded or staged for writing. */
struct AssetFileRevision
{
    std::filesystem::file_time_type writeTime {};
    std::uintmax_t size = 0;
    std::optional<std::uint64_t> fingerprint;
};

using AssetFileRevisions = std::map<std::filesystem::path, AssetFileRevision>;

namespace detail
{
constexpr std::uint64_t kAssetFingerprintOffsetBasis = 14695981039346656037ULL;

/** @brief Extends a 64-bit FNV-1a hash without copying the bytes. */
inline std::uint64_t AppendAssetFingerprint(std::uint64_t hash, const std::string_view bytes) noexcept
{
    for (const char byte : bytes)
    {
        hash ^= static_cast<unsigned char>(byte);
        hash *= 1099511628211ULL;
    }
    return hash;
}
} // namespace detail

/** @brief Records a revision from already available bytes; performs no filesystem access. */
inline AssetFileRevision MakeAssetFileRevision(const std::string_view bytes,
                                               const std::filesystem::file_time_type writeTime) noexcept
{
    AssetFileRevision revision;
    revision.writeTime = writeTime;
    revision.size = bytes.size();
    if (revision.size <= kMaxAssetFingerprintBytes)
    {
        revision.fingerprint = detail::AppendAssetFingerprint(detail::kAssetFingerprintOffsetBasis, bytes);
    }
    return revision;
}
} // namespace mfd
