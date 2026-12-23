// Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
// Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

#include "kshar/plugin_abi.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace kshar::plugins {

namespace {

void set_error(std::string* out_error, std::string_view msg) {
    if (out_error != nullptr) {
        out_error->assign(msg);
    }
}

[[nodiscard]] bool is_lower_alnum(char ch) noexcept {
    return (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9');
}

[[nodiscard]] bool is_ascii_printable(char ch) noexcept {
    const auto byte = static_cast<unsigned char>(ch);
    return byte >= 0x20U && byte <= 0x7EU;
}

[[nodiscard]] bool bounded_cstr_view(const char* ptr, std::size_t max_len,
                                     std::string_view& out_view) noexcept {
    if (ptr == nullptr) {
        return false;
    }
    std::size_t len = 0U;
    while (len <= max_len && ptr[len] != '\0') {
        if (!is_ascii_printable(ptr[len])) {
            return false;
        }
        ++len;
    }
    if (len == 0U || len > max_len) {
        return false;
    }
    out_view = std::string_view(ptr, len);
    return true;
}

[[nodiscard]] std::uint32_t read_le32(const std::uint8_t* src) noexcept {
    return static_cast<std::uint32_t>(src[0]) |
           (static_cast<std::uint32_t>(src[1]) << 8U) |
           (static_cast<std::uint32_t>(src[2]) << 16U) |
           (static_cast<std::uint32_t>(src[3]) << 24U);
}

[[nodiscard]] StatusCode validate_descriptor_core(
    std::uint32_t magic, std::uint32_t struct_size, std::uint32_t abi_major,
    std::uint32_t abi_minor, std::uint8_t raw_kind, std::uint8_t flags, std::uint16_t reserved,
    std::uint32_t reserved2, std::string_view plugin_id, std::string_view name,
    std::string_view version, std::string_view author, bool has_init, bool has_shutdown,
    bool has_fault, bool has_stress, std::string* out_error) {
    if (magic != kPluginAbiMagic) {
        set_error(out_error, "invalid plugin ABI magic");
        return StatusCode::PluginAbiMismatch;
    }
    if (struct_size != sizeof(PluginDescriptor)) {
        set_error(out_error, "plugin descriptor struct_size mismatch");
        return StatusCode::PluginAbiMismatch;
    }
    if (abi_major != kPluginAbiMajor || abi_minor > kPluginAbiMinor) {
        set_error(out_error, "unsupported plugin ABI version");
        return StatusCode::PluginAbiMismatch;
    }
    if (flags != 0U || reserved != 0U || reserved2 != 0U) {
        set_error(out_error, "non-zero reserved plugin descriptor flags");
        return StatusCode::PluginAbiMismatch;
    }
    if (raw_kind < static_cast<std::uint8_t>(PluginKind::FaultModel) ||
        raw_kind > static_cast<std::uint8_t>(PluginKind::MetricObserver)) {
        set_error(out_error, "unknown plugin kind");
        return StatusCode::PluginAbiMismatch;
    }
    if (!is_valid_plugin_id(plugin_id)) {
        set_error(out_error, "invalid plugin_id identifier");
        return StatusCode::InvalidArgument;
    }
    if (name.empty() || name.size() > kMaxPluginTextLength) {
        set_error(out_error, "invalid plugin name length");
        return StatusCode::InvalidArgument;
    }
    if (!is_valid_semver(version)) {
        set_error(out_error, "invalid plugin semantic version");
        return StatusCode::InvalidArgument;
    }
    if (author.empty() || author.size() > kMaxPluginTextLength) {
        set_error(out_error, "invalid plugin author length");
        return StatusCode::InvalidArgument;
    }
    if (has_init != has_shutdown) {
        set_error(out_error, "init_fn and shutdown_fn must either both be set or both null");
        return StatusCode::PluginAbiMismatch;
    }

    const auto kind = static_cast<PluginKind>(raw_kind);
    if ((kind == PluginKind::FaultModel || kind == PluginKind::MetricObserver) && !has_fault) {
        set_error(out_error, "fault/metric plugin missing fault_fn entry point");
        return StatusCode::PluginAbiMismatch;
    }
    if (kind == PluginKind::StressKernel && !has_stress) {
        set_error(out_error, "stress plugin missing stress_fn entry point");
        return StatusCode::PluginAbiMismatch;
    }
    return StatusCode::Ok;
}

} // namespace

bool is_valid_plugin_id(std::string_view plugin_id) noexcept {
    if (plugin_id.size() < kMinPluginIdLength || plugin_id.size() > kMaxPluginIdLength) {
        return false;
    }
    if (!is_lower_alnum(plugin_id.front()) || !is_lower_alnum(plugin_id.back())) {
        return false;
    }
    char prev = '\0';
    for (const char ch : plugin_id) {
        const bool ok_char = is_lower_alnum(ch) || ch == '.' || ch == '_' || ch == '-';
        if (!ok_char) {
            return false;
        }
        if (prev == '.' && ch == '.') {
            return false;
        }
        prev = ch;
    }
    return true;
}

bool is_valid_semver(std::string_view version) noexcept {
    if (version.empty() || version.size() > 32U) {
        return false;
    }
    std::size_t part_count = 0U;
    std::size_t pos = 0U;
    while (pos < version.size()) {
        const std::size_t dot = version.find('.', pos);
        const std::size_t end = (dot == std::string_view::npos) ? version.size() : dot;
        const std::size_t part_len = end - pos;
        if (part_len == 0U || part_len > 6U) {
            return false;
        }
        for (std::size_t i = pos; i < end; ++i) {
            if (version[i] < '0' || version[i] > '9') {
                return false;
            }
        }
        if (part_len > 1U && version[pos] == '0') {
            return false;
        }
        ++part_count;
        if (dot == std::string_view::npos) {
            break;
        }
        if (dot + 1U >= version.size()) {
            return false;
        }
        pos = dot + 1U;
    }
    return part_count == 3U;
}

StatusCode validate_plugin_descriptor(const PluginDescriptor* desc, std::string* out_error) {
    if (out_error != nullptr) {
        out_error->clear();
    }
    if (desc == nullptr) {
        set_error(out_error, "null plugin descriptor");
        return StatusCode::InvalidArgument;
    }

    std::string_view id_view;
    std::string_view name_view;
    std::string_view ver_view;
    std::string_view author_view;
    if (!bounded_cstr_view(desc->plugin_id, kMaxPluginIdLength, id_view) ||
        !bounded_cstr_view(desc->name, kMaxPluginTextLength, name_view) ||
        !bounded_cstr_view(desc->version, 32U, ver_view) ||
        !bounded_cstr_view(desc->author, kMaxPluginTextLength, author_view)) {
        set_error(out_error, "missing, non-printable, or overlong descriptor metadata string");
        return StatusCode::InvalidArgument;
    }

    return validate_descriptor_core(
        desc->magic, desc->struct_size, desc->abi_major, desc->abi_minor,
        static_cast<std::uint8_t>(desc->kind), desc->flags, desc->reserved, desc->reserved2,
        id_view, name_view, ver_view, author_view, desc->init_fn != nullptr,
        desc->shutdown_fn != nullptr, desc->fault_fn != nullptr, desc->stress_fn != nullptr,
        out_error);
}

StatusCode validate_plugin_descriptor_bytes(const std::uint8_t* data, std::size_t len,
                                            std::string* out_error) {
    if (out_error != nullptr) {
        out_error->clear();
    }
    if (data == nullptr || len < kPluginSerializedHeaderBytes) {
        set_error(out_error, "truncated serialized plugin descriptor");
        return StatusCode::PluginAbiMismatch;
    }

    // Serialized layout (32B header + 4 length-prefixed UTF-8 strings):
    // 0..4 magic, 4..8 struct_size, 8..12 abi_major, 12..16 abi_minor,
    // 16 kind, 17 flags, 18..20 reserved, 20..24 reserved2,
    // 24 id_len, 25 name_len, 26 ver_len, 27 author_len, 28 fn_mask, 29..32 pad.
    const std::uint32_t magic = read_le32(data + 0U);
    const std::uint32_t struct_size = read_le32(data + 4U);
    const std::uint32_t abi_major = read_le32(data + 8U);
    const std::uint32_t abi_minor = read_le32(data + 12U);
    const std::uint8_t raw_kind = data[16];
    const std::uint8_t flags = data[17];
    const auto reserved = static_cast<std::uint16_t>(
        static_cast<std::uint32_t>(data[18]) | (static_cast<std::uint32_t>(data[19]) << 8U));
    const std::uint32_t reserved2 = read_le32(data + 20U);

    const std::size_t id_len = data[24];
    const std::size_t name_len = data[25];
    const std::size_t ver_len = data[26];
    const std::size_t author_len = data[27];
    const std::uint8_t fn_mask = data[28];

    const std::size_t total_str_bytes = id_len + name_len + ver_len + author_len;
    if ((len - kPluginSerializedHeaderBytes) != total_str_bytes) {
        set_error(out_error, "serialized descriptor string length mismatch");
        return StatusCode::InvalidArgument;
    }

    const auto* cursor = data + kPluginSerializedHeaderBytes;
    auto next_printable = [&](std::size_t n, std::string_view& out_sv) noexcept -> bool {
        if (n == 0U) {
            return false;
        }
        for (std::size_t i = 0U; i < n; ++i) {
            if (!is_ascii_printable(static_cast<char>(cursor[i]))) {
                return false;
            }
        }
        out_sv = std::string_view(reinterpret_cast<const char*>(cursor), n);
        cursor += n;
        return true;
    };

    std::string_view id_view;
    std::string_view name_view;
    std::string_view ver_view;
    std::string_view author_view;
    if (!next_printable(id_len, id_view) || !next_printable(name_len, name_view) ||
        !next_printable(ver_len, ver_view) || !next_printable(author_len, author_view)) {
        set_error(out_error, "non-printable or empty serialized metadata string");
        return StatusCode::InvalidArgument;
    }

    return validate_descriptor_core(
        magic, struct_size, abi_major, abi_minor, raw_kind, flags, reserved, reserved2, id_view,
        name_view, ver_view, author_view, (fn_mask & 0x01U) != 0U, (fn_mask & 0x02U) != 0U,
        (fn_mask & 0x04U) != 0U, (fn_mask & 0x08U) != 0U, out_error);
}

} // namespace kshar::plugins
