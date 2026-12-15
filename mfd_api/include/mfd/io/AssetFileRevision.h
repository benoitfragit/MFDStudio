/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Revision of an authored asset file, recorded from the bytes that were read or written.
 */

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string_view>

namespace mfd
{
/**
 * @brief Content comparison limit for authored file revisions, in bytes.
 * @note A revision of more bytes carries no fingerprint: only its write time and size can be compared.
 */
constexpr std::uintmax_t kMaxAssetFingerprintBytes = 4U * 1024U * 1024U;

/** @brief Metadata and optional content fingerprint of bytes actually loaded or staged for writing. */
struct AssetFileRevision
{
    /** @brief Last write time of the file observed when the bytes were read or written. */
    std::filesystem::file_time_type writeTime {};
    /** @brief Number of bytes read or written. */
    std::uintmax_t size = 0;
    /** @brief 64-bit FNV-1a hash of the bytes; empty when @ref size exceeds @ref kMaxAssetFingerprintBytes. */
    std::optional<std::uint64_t> fingerprint;
};

/** @brief Revisions of several files, keyed by the lexically normalized path of each file. */
using AssetFileRevisions = std::map<std::filesystem::path, AssetFileRevision>;

namespace detail
{
/** @brief Start value of the 64-bit FNV-1a hash used as content fingerprint. */
constexpr std::uint64_t kAssetFingerprintOffsetBasis = 14695981039346656037ULL;

/**
 * @brief Extends a 64-bit FNV-1a hash without copying the bytes.
 * @param hash Hash of the bytes seen so far; @ref kAssetFingerprintOffsetBasis for the first block.
 * @param bytes Next block of file content.
 * @return Hash of the content up to the end of @p bytes.
 */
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

/**
 * @brief Records a revision from already available bytes; performs no filesystem access.
 * @param bytes Complete content of the file as it was read or as it is about to be written.
 * @param writeTime Last write time of the file that goes with @p bytes.
 * @return Revision holding @p writeTime and the size of @p bytes. The fingerprint is set only when
 * that size does not exceed @ref kMaxAssetFingerprintBytes; larger content is never hashed.
 */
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
