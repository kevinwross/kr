#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The LOAD picker's filter list, shared by every host. The Win32 OPENFILENAME
// filter string, Linux zenity and the kdialog fallback all render this one
// list, so the three platforms offer the same rows in the same order. The first
// row is the DEFAULT: the active VM's image extension plus C/C++/assembly
// sources, so a source file is selectable without changing the filter. The
// image-only, source-only, project, all-machine-image and all-files rows follow.
//
// The model is platform-neutral data; each host spells it in its own syntax
// (`windows_file_filter_string` here, zenity/kdialog in krdbg/picker.h).
namespace krdbg::platform {

// One row of the picker: the label the dialog shows and the bare glob patterns
// it accepts. The all-files row is "*" here; the Win32 renderer spells it "*.*"
// because that is the common dialog's conventional all-files pattern.
struct FileFilter {
    std::string label;
    std::vector<std::string> patterns;
};

// The VM image extensions the LOAD picker offers. KR16 is out of scope; an
// unknown or empty target falls back to every machine image.
inline constexpr const char* kMachineImagePatterns[] = {
    "*.kr32", "*.kr216", "*.kr232", "*.bin"};
// C, C++ and assembly sources the host build chain accepts.
inline constexpr const char* kSourcePatterns[] = {
    "*.c", "*.cc", "*.cpp", "*.cxx", "*.s"};

[[nodiscard]] inline bool known_load_target(std::string_view target) {
    return target == "kr32" || target == "kr216" || target == "kr232";
}

// The LOAD picker's filters in display order. The first row is the default;
// the active VM's image row is image-only, and the no-target fallback opens on
// all machine images plus sources.
[[nodiscard]] inline std::vector<FileFilter> load_file_filters(
    std::string_view target) {
    std::vector<std::string> machine_images;
    for (const char* pattern : kMachineImagePatterns) {
        machine_images.emplace_back(pattern);
    }
    std::vector<std::string> sources;
    for (const char* pattern : kSourcePatterns) {
        sources.emplace_back(pattern);
    }

    std::vector<FileFilter> filters;
    const std::vector<std::string> project_patterns = {
        "*.kr32proj", "*.kr216proj", "*.kr232proj", "*.krproj"};
    if (known_load_target(target)) {
        const std::string vm(target);
        std::vector<std::string> default_patterns = {"*." + vm};
        default_patterns.insert(default_patterns.end(), sources.begin(),
                                sources.end());
        default_patterns.insert(default_patterns.end(), project_patterns.begin(),
                                project_patterns.end());
        filters.push_back(
            {vm + " projects, images and sources", std::move(default_patterns)});
        filters.push_back({vm + " images", {"*." + vm}});
    } else {
        std::vector<std::string> default_patterns = machine_images;
        default_patterns.insert(default_patterns.end(), sources.begin(),
                                sources.end());
        default_patterns.insert(default_patterns.end(), project_patterns.begin(),
                                project_patterns.end());
        filters.push_back(
            {"Projects, machine images and sources", std::move(default_patterns)});
        filters.push_back({"Machine images", machine_images});
    }
    filters.push_back({"Source and assembly files", sources});
    filters.push_back({"Project files",
                       project_patterns});
    filters.push_back({"All machine images", machine_images});
    filters.push_back({"All files", {"*"}});
    return filters;
}

// The Win32 OPENFILENAME filter string: "label\0pattern;pattern\0" for each
// row and one extra terminating NUL. It is returned as a std::string because
// it carries embedded NULs; the Win32 window converts it to UTF-16 with the
// explicit length so the separators survive.
[[nodiscard]] inline std::string windows_file_filter_string(
    std::string_view target) {
    std::string filters;
    for (const FileFilter& filter : load_file_filters(target)) {
        filters += filter.label;
        filters.push_back('\0');
        bool first = true;
        for (const std::string& pattern : filter.patterns) {
            if (!first) {
                filters.push_back(';');
            }
            first = false;
            filters += pattern == "*" ? "*.*" : pattern;
        }
        filters.push_back('\0');
    }
    filters.push_back('\0');
    return filters;
}

} // namespace krdbg::platform
