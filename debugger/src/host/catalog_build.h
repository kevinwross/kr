#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#include "krdbg/target_catalog.h"

// Catalog build rules shared by the project builder and the single-source
// BuildChain (G-264). Both engines resolve runtime and library units from the
// installed target catalog, so a source build and a project build compile and
// link the same assets with the same flags and in the same order.
namespace krdbg::host::catalog_build {

// A content fingerprint of one catalog layer document: its path plus a
// size/FNV-1a digest of its bytes, or an explicit absent/unreadable marker.
// Catalog caches compare these so an edited, added or removed overlay (or base
// catalog) reloads the layered catalog in the same session.
[[nodiscard]] inline std::string catalog_file_fingerprint(
    std::string_view path) {
    if (path.empty()) {
        return "<none>";
    }
    const std::filesystem::path file{std::string(path)};
    std::error_code code;
    if (!std::filesystem::is_regular_file(file, code) || code) {
        return std::string(path) + ":absent";
    }
    std::ifstream input(file, std::ios::binary);
    if (!input) {
        return std::string(path) + ":unreadable";
    }
    std::string bytes((std::istreambuf_iterator<char>(input)),
                      std::istreambuf_iterator<char>());
    if (input.bad()) {
        return std::string(path) + ":unreadable";
    }
    std::uint64_t hash = 1469598103934665603ULL;
    for (const char byte : bytes) {
        hash ^= static_cast<unsigned char>(byte);
        hash *= 1099511628211ULL;
    }
    return std::string(path) + ":" + std::to_string(bytes.size()) + ":" +
           std::to_string(hash);
}

// The cache identity of a target's catalog inputs: every toolchain candidate
// document plus the optional user and project overlay documents. Any content,
// path or existence change changes the signature.
[[nodiscard]] inline std::string catalog_layer_signature(
    const std::vector<std::string>& toolchain_candidates,
    const TargetCatalogOverlayLayer& user,
    const TargetCatalogOverlayLayer& project) {
    std::string signature;
    for (const std::string& path : toolchain_candidates) {
        signature += catalog_file_fingerprint(path) + "|";
    }
    signature += "user=" + catalog_file_fingerprint(user.file) + "|";
    signature += "project=" + catalog_file_fingerprint(project.file);
    return signature;
}

// The catalog layers for one target: the installed toolchain catalog plus the
// optional user overlay (from the directory holding the active user settings
// document) and project overlay (from the project root). Empty paths mean the
// layer is absent. This is the single resolver used by the project builder and
// the single-source BuildChain so both read the same merged catalog (ADR 0087).
[[nodiscard]] inline TargetCatalogLayerPaths catalog_layer_paths(
    std::string_view sysroot, std::string_view user_config_directory,
    std::string_view project_root, std::string_view target) {
    TargetCatalogLayerPaths layers;
    layers.toolchain =
        target_catalog_path_from_sysroot(sysroot, target);
    if (!user_config_directory.empty()) {
        layers.user =
            target_catalog_user_overlay_layer(user_config_directory, target);
    }
    if (!project_root.empty()) {
        layers.project =
            target_catalog_project_overlay_layer(project_root, target);
    }
    // When the active user settings document is the workspace file
    // (<root>/.krdbg/user-settings.json), the user and project overlay paths
    // coincide. Load that document once as the project layer so its paths
    // resolve against the project root.
    if (!layers.user.file.empty() && !layers.project.file.empty() &&
        std::filesystem::path(layers.user.file).lexically_normal() ==
            std::filesystem::path(layers.project.file).lexically_normal()) {
        layers.user = TargetCatalogOverlayLayer{};
    }
    return layers;
}

// The first catalog error rendered with the layer file that produced it. A
// diagnostic without a file falls back to `fallback_file` (normally the
// expected toolchain catalog path).
[[nodiscard]] inline std::string first_catalog_error(
    const TargetCatalogDiagnostics& diagnostics,
    std::string_view fallback_file = {}) {
    for (const TargetCatalogDiagnostic& diagnostic : diagnostics.items) {
        if (diagnostic.severity != TargetCatalogSeverity::Error) {
            continue;
        }
        if (!diagnostic.file.empty()) {
            return format_catalog_diagnostic(diagnostic);
        }
        return format_catalog_diagnostic(diagnostic, fallback_file);
    }
    return {};
}

// The linker settings a catalog item contributes. Item fields win over the
// project/call-site value; a unit's non-empty entry/base is the fallback when
// the item leaves it empty.
struct LinkSettings {
    std::string entry;
    std::string base;
};

[[nodiscard]] inline bool unit_is_assembly(const TargetCatalogUnit& unit) {
    return std::filesystem::path(unit.path).extension() == ".s";
}

// A catalog source unit compiles with krc unless it is assembly that needs no
// compiler-side flag: krc -c refuses assembly for kr32, so such a unit is
// assembled by krld as a direct link input (the same shape a user `.s` source
// has). Far-call assembly and assembly with compile flags still go through krc,
// which owns --far-calls and the extra flags. Object units link as-is.
[[nodiscard]] inline bool catalog_unit_compiles(const TargetCatalogUnit& unit,
                                                bool far_calls) {
    if (unit.kind == TargetCatalogUnitKind::Object) {
        return false;
    }
    if (!unit_is_assembly(unit)) {
        return true;
    }
    return far_calls || !unit.compile_flags.empty();
}

[[nodiscard]] inline bool unit_far_calls(bool project_far_calls,
                                         const TargetCatalogItem& item,
                                         const TargetCatalogUnit& unit) {
    return project_far_calls || item.far_calls || unit.far_calls;
}

[[nodiscard]] inline LinkSettings item_link_settings(
    const TargetCatalogItem& item) {
    LinkSettings settings;
    settings.entry = item.entry;
    settings.base = item.base;
    for (const TargetCatalogUnit& unit : item.units) {
        if (settings.entry.empty() && !unit.entry.empty()) {
            settings.entry = unit.entry;
        }
        if (settings.base.empty() && !unit.base.empty()) {
            settings.base = unit.base;
        }
    }
    return settings;
}

} // namespace krdbg::host::catalog_build
