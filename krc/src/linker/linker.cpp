#include "linker/linker.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <ios>
#include <limits>
#include <map>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "krc/debug/kdbg.h"

#include "debug/debug_record_text.h"

namespace krc::linker {

std::string overflow_message(std::uint64_t value, std::uint8_t width, std::size_t offset,
                             bool pc_relative, std::string_view section,
                             std::string_view symbol) {
    // The value is the unsigned bit pattern the linker would have written. In a
    // signed PC-relative field a rejected value can therefore look in range in
    // hex: a rel16 displacement of 0x8000..0xFFFF is a positive value past
    // +32767, not a negative jump. For that case name the site (section, target
    // and operand offset) and the signed range that was exceeded; the absolute
    // case keeps its historical message unchanged.
    std::ostringstream detail;
    detail << "link relocation overflows its width (value 0x" << std::hex << std::uppercase
           << value << std::dec << ", width " << static_cast<unsigned>(width)
           << ", offset " << offset;
    if (pc_relative) {
        if (!section.empty()) {
            detail << ", section '" << section << "'";
        }
        if (!symbol.empty()) {
            detail << ", target '" << symbol << "'";
        }
        if (width > 0 && width < 8) {
            const auto bits = static_cast<unsigned>(width) * 8u;
            const auto signed_min = -(1LL << (bits - 1));
            const auto signed_max = (1LL << (bits - 1)) - 1;
            detail << "; a PC-relative displacement must be in " << signed_min << ".."
                   << signed_max;
        }
    }
    detail << ")";
    // Name the remedy for the one case that has one: a call or branch the
    // displacement cannot reach is linked wide with `--far-calls`, and a message
    // that only reports the overflow leaves the reader to discover the flag. Other
    // relocations have no such option, so they say nothing.
    if (pc_relative) {
        detail << "; a call or branch this far from its target needs --far-calls "
                  "(krc -c --far-calls)";
    }
    return detail.str();
}

namespace {

constexpr std::uint32_t kUndefinedSection = 0xFFFFFFFFu;
constexpr std::uint32_t kK32HeaderSize = 64;
constexpr std::uint32_t kK32SectionSize = 32;
constexpr std::uint32_t kK32SymbolSize = 20;

std::uint64_t align_up(std::uint64_t value, std::uint64_t alignment) {
    if (alignment <= 1) {
        return value;
    }
    return (value + alignment - 1) / alignment * alignment;
}

void write_u16(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint16_t value) {
    bytes[offset + 0] = static_cast<std::uint8_t>(value & 0xFF);
    bytes[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xFF);
}

void write_u32(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint32_t value) {
    for (unsigned index = 0; index < 4; ++index) {
        bytes[offset + index] = static_cast<std::uint8_t>((value >> (index * 8)) & 0xFF);
    }
}

bool write_value(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint64_t value,
                 std::uint8_t width, bool pc_relative, std::string_view section,
                 std::string_view symbol, std::string& error) {
    if (offset + width > bytes.size()) {
        error = "link relocation is outside its section";
        return false;
    }
    if (width != 1 && width != 2 && width != 4 && width != 8) {
        error = "link relocation width is unsupported";
        return false;
    }
    if (width < 8) {
        // An absolute field is unsigned, and a wrapped negative two's-complement
        // value that fits the signed range is accepted as well; reject only a
        // genuine overflow. A PC-relative field is a signed displacement: the
        // target may sit behind the instruction that branches to it, so only the
        // signed range is in range. Testing the unsigned limit for PC-relative
        // let a forward call past +32767 (rel16 0x8000..0xFFFF) wrap into a
        // negative displacement and link to a garbage target instead of failing.
        const auto limit = (1ULL << (width * 8)) - 1;
        const auto signed_min = -(1LL << (width * 8 - 1));
        const auto signed_max = (1LL << (width * 8 - 1)) - 1;
        const auto as_signed = static_cast<std::int64_t>(value);
        const bool overflow =
            pc_relative ? (as_signed < signed_min || as_signed > signed_max)
                        : (value > limit &&
                           (as_signed < signed_min || as_signed > signed_max));
        if (overflow) {
            error = overflow_message(value, width, offset, pc_relative, section, symbol);
            return false;
        }
    }
    for (std::uint8_t index = 0; index < width; ++index) {
        bytes[offset + index] = static_cast<std::uint8_t>((value >> (index * 8)) & 0xFF);
    }
    return true;
}

int section_priority(KroSectionType type) {
    switch (type) {
    case KroSectionType::Text:
        return 1;
    case KroSectionType::Rodata:
        return 2;
    case KroSectionType::Data:
        return 3;
    case KroSectionType::Bss:
        return 4;
    default:
        return 5;
    }
}

std::uint16_t kr32_section_type(KroSectionType type) {
    switch (type) {
    case KroSectionType::Text:
        return 1;
    case KroSectionType::Rodata:
        return 2;
    case KroSectionType::Data:
        return 3;
    case KroSectionType::Bss:
        return 4;
    case KroSectionType::Debug:
        return 5;
    default:
        return 0;
    }
}

// Section-level garbage collection plan. `reachable` is per input object and
// `section_reachable` is per section; both are computed before layout because
// the merged section contents (and the exception table) depend on what survived.
struct GcPlan {
    std::vector<bool> reachable;
    std::vector<std::vector<bool>> section_reachable;
    // Local data symbols reached by a relocation from a reachable section. A
    // local static the retained code never touches still sits in the monolithic
    // `.data`, but its debug record describes nothing the program can use.
    std::vector<std::unordered_set<std::string>> referenced_local_data;
};

struct GcDefinition {
    std::size_t object = 0;
    std::size_t section = 0;
    bool weak = false;
};

// The canonical target of a name: strong over weak, else the first definition
// in input order. Locals stay out of this table; they resolve only within their
// own object, as they do in the final definitions table. Keying a single map by
// every symbol's name let an earlier object's local label shadow a later
// object's global (eh.kro's local `__krc_eh_terminate` against libc.kro's
// global), so the walk kept the wrong section and the link failed after layout
// with `undefined symbol '__krc_eh_terminate'`.
bool compute_gc_plan(std::span<const KroObject> objects, const LinkOptions& options,
                     GcPlan& plan, std::string& error) {
    plan.reachable.assign(objects.size(), false);
    plan.section_reachable.resize(objects.size());
    plan.referenced_local_data.clear();
    plan.referenced_local_data.resize(objects.size());
    for (std::size_t object_index = 0; object_index < objects.size(); ++object_index) {
        plan.section_reachable[object_index].assign(
            objects[object_index].sections.size(), false);
    }

    std::unordered_map<std::string, GcDefinition> definitions;
    for (std::size_t object_index = 0; object_index < objects.size(); ++object_index) {
        const auto& object = objects[object_index];
        for (const auto& symbol : object.symbols) {
            if (symbol.name.empty() || symbol.section == kUndefinedSection) {
                continue;
            }
            if (symbol.section >= object.sections.size()) {
                error = "symbol '" + symbol.name + "' has an invalid section";
                return false;
            }
            if (symbol.binding == KroSymbolBinding::Local) {
                continue;
            }
            const bool weak = symbol.binding == KroSymbolBinding::Weak;
            const auto [found, inserted] = definitions.emplace(
                symbol.name,
                GcDefinition{object_index, static_cast<std::size_t>(symbol.section), weak});
            if (!inserted && found->second.weak && !weak) {
                found->second = GcDefinition{
                    object_index, static_cast<std::size_t>(symbol.section), false};
            }
            // Two strong definitions keep the first here; the final definitions
            // table reports the duplicate when both objects survive.
        }
    }

    std::vector<std::pair<std::size_t, std::size_t>> pending;
    const auto mark = [&](std::size_t object_index, std::size_t section_index) {
        if (plan.section_reachable[object_index][section_index]) {
            return;
        }
        plan.section_reachable[object_index][section_index] = true;
        pending.emplace_back(object_index, section_index);
    };

    const auto entry = definitions.find(options.entry_symbol);
    if (entry == definitions.end()) {
        error = "garbage collection found no section defining '" +
                options.entry_symbol + "'";
        return false;
    }
    mark(entry->second.object, entry->second.section);

    // Startup walks `.init_array` through the synthetic `__init_array_start/end`
    // symbols, which are not object definitions, so no relocation reaches the
    // array. Each array entry is an indirect call the relocation walk cannot
    // find; root every init/fini array so its constructors and destructors stay.
    for (std::size_t object_index = 0; object_index < objects.size(); ++object_index) {
        const auto& object = objects[object_index];
        for (std::size_t section_index = 0; section_index < object.sections.size();
             ++section_index) {
            const auto& section = object.sections[section_index];
            if (section.name == ".init_array" || section.name == ".fini_array") {
                mark(object_index, section_index);
            }
        }
    }

    while (!pending.empty()) {
        const auto [object_index, section_index] = pending.back();
        pending.pop_back();
        const auto& object = objects[object_index];
        for (const auto& relocation : object.relocations) {
            if (relocation.section != section_index) {
                continue;
            }
            if (relocation.symbol >= object.symbols.size()) {
                continue;
            }
            const auto& symbol = object.symbols[relocation.symbol];
            std::size_t target_object = 0;
            std::size_t target_section = 0;
            if (symbol.section != kUndefinedSection &&
                symbol.binding == KroSymbolBinding::Local) {
                if (symbol.section >= object.sections.size()) {
                    error = "symbol '" + symbol.name + "' has an invalid section";
                    return false;
                }
                target_object = object_index;
                target_section = symbol.section;
            } else {
                const auto found = definitions.find(symbol.name);
                if (found == definitions.end()) {
                    // An undefined name with no definition (a synthetic
                    // `__heap_start`, or a reference layout will diagnose) gives
                    // the walk no section to keep.
                    continue;
                }
                target_object = found->second.object;
                target_section = found->second.section;
            }
            if (symbol.binding == KroSymbolBinding::Local &&
                target_section < objects[target_object].sections.size()) {
                const auto type =
                    objects[target_object].sections[target_section].type;
                if (type != KroSectionType::Text &&
                    type != KroSectionType::Debug) {
                    plan.referenced_local_data[target_object].insert(symbol.name);
                }
            }
            mark(target_object, target_section);
        }
    }

    for (std::size_t object_index = 0; object_index < objects.size(); ++object_index) {
        bool any = false;
        for (const bool kept : plan.section_reachable[object_index]) {
            any = any || kept;
        }
        if (!any) {
            continue;
        }
        plan.reachable[object_index] = true;
        for (std::size_t section_index = 0;
             section_index < objects[object_index].sections.size(); ++section_index) {
            const auto& section = objects[object_index].sections[section_index];
            if (section.type == KroSectionType::Debug ||
                section.name == ".cpp_except") {
                // Debug data and the exception table describe the code that
                // survived; neither is the target of a relocation, so GC
                // cannot discover them by reachability.
                plan.section_reachable[object_index][section_index] = true;
            }
        }
    }
    return true;
}

// Descriptor record layout per target: a magic word, the function start and end,
// a target-specific middle (frame size on KR32/KR216), the region count, then
// three words per protected region. Only these targets' descriptors are parsed;
// another target's `.cpp_except` is left untouched.
struct DescriptorFormat {
    std::size_t word_size = 0;
    std::uint32_t magic = 0;
    std::size_t count_offset = 0;
};

bool descriptor_format(std::uint32_t target_id, DescriptorFormat& format) {
    switch (target_id) {
        case 1:  // KR32
            format = DescriptorFormat{4, 0x4845524Bu, 16};
            return true;
        case 4:  // KR216
            format = DescriptorFormat{2, 0xE216u, 8};
            return true;
        case 5:  // KR232
            format = DescriptorFormat{4, 0x48453233u, 12};
            return true;
        default:
            return false;
    }
}

std::uint32_t read_word(const std::vector<std::uint8_t>& data, std::size_t offset,
                        std::size_t width) {
    std::uint32_t value = 0;
    for (std::size_t index = 0; index < width; ++index) {
        value |= static_cast<std::uint32_t>(data[offset + index]) << (index * 8);
    }
    return value;
}

struct DescriptorInterval {
    std::size_t begin = 0;
    std::size_t end = 0;
    std::size_t new_begin = 0;
    bool kept = false;
};

struct DescriptorSectionPrune {
    std::size_t section = 0;
    std::vector<std::uint8_t> data;
    std::vector<DescriptorInterval> intervals;
};

struct ObjectPrune {
    std::size_t object = 0;
    std::vector<DescriptorSectionPrune> sections;
};

// A `.cpp_except` record describes the function whose `.text.<name>` section
// it names. GC keeps the section but does not traverse descriptor relocations,
// so a record whose function was collected would leave the table pointing at an
// absent function (the `_op_add` failure on cpp_string). Drop those records and
// rebase the survivors; the table stays one contiguous allocation, which is what
// the unwinder walks.
bool collect_descriptor_prune(const KroObject& object, std::size_t object_index,
                              const GcPlan& plan, const DescriptorFormat& format,
                              bool& changed, std::vector<DescriptorSectionPrune>& out,
                              std::string& error) {
    const std::string prefix =
        "garbage collection cannot read the '.cpp_except' section of object " +
        std::to_string(object_index) + ": ";
    for (std::size_t section_index = 0; section_index < object.sections.size();
         ++section_index) {
        const auto& section = object.sections[section_index];
        if (section.name != ".cpp_except" ||
            !plan.section_reachable[object_index][section_index]) {
            continue;
        }
        const auto& data = section.data;
        if (data.empty()) {
            continue;
        }
        const std::size_t header_size = format.count_offset + format.word_size;
        const std::size_t region_size = 3 * format.word_size;
        std::vector<DescriptorInterval> intervals;
        std::vector<std::uint8_t> kept_data;
        std::size_t cursor = 0;
        while (cursor < data.size()) {
            if (data.size() - cursor < format.word_size * 2) {
                error = prefix + "a descriptor header is truncated";
                return false;
            }
            const auto magic = read_word(data, cursor, format.word_size);
            if (magic != format.magic) {
                std::ostringstream message;
                message << prefix << "unrecognized descriptor magic 0x" << std::hex
                        << magic;
                error = message.str();
                return false;
            }
            if (data.size() - cursor < header_size) {
                error = prefix + "a descriptor header is truncated";
                return false;
            }
            const auto count = read_word(data, cursor + format.count_offset,
                                         format.word_size);
            const std::size_t record_size =
                header_size + static_cast<std::size_t>(count) * region_size;
            if (record_size < header_size || data.size() - cursor < record_size) {
                error = prefix + "a descriptor record runs past the end of the section";
                return false;
            }
            const std::size_t function_offset = cursor + format.word_size;
            const KroRelocation* function_relocation = nullptr;
            for (const auto& relocation : object.relocations) {
                if (relocation.section == section_index &&
                    relocation.offset == function_offset) {
                    if (function_relocation != nullptr) {
                        error = prefix +
                                "a descriptor has two function-start relocations";
                        return false;
                    }
                    function_relocation = &relocation;
                }
            }
            if (function_relocation == nullptr) {
                error = prefix + "a descriptor has no function-start relocation";
                return false;
            }
            if (function_relocation->symbol >= object.symbols.size()) {
                error = prefix + "a descriptor names an invalid symbol";
                return false;
            }
            const auto& function_symbol =
                object.symbols[function_relocation->symbol];
            bool keep = true;
            if (function_symbol.section != kUndefinedSection) {
                if (function_symbol.section >= object.sections.size()) {
                    error = prefix + "the function symbol '" + function_symbol.name +
                            "' has an invalid section";
                    return false;
                }
                keep = plan.section_reachable[object_index][function_symbol.section];
            }
            DescriptorInterval interval;
            interval.begin = cursor;
            interval.end = cursor + record_size;
            interval.kept = keep;
            if (keep) {
                interval.new_begin = kept_data.size();
                kept_data.insert(
                    kept_data.end(),
                    data.begin() + static_cast<std::ptrdiff_t>(cursor),
                    data.begin() + static_cast<std::ptrdiff_t>(cursor + record_size));
            }
            intervals.push_back(interval);
            cursor += record_size;
        }
        for (const auto& relocation : object.relocations) {
            if (relocation.section != section_index) {
                continue;
            }
            bool in_record = false;
            for (const auto& interval : intervals) {
                if (relocation.offset >= interval.begin &&
                    relocation.offset < interval.end) {
                    in_record = true;
                    break;
                }
            }
            if (!in_record) {
                error = prefix + "a relocation at offset " +
                        std::to_string(relocation.offset) +
                        " is outside every descriptor record";
                return false;
            }
        }
        const bool any_dropped =
            std::any_of(intervals.begin(), intervals.end(),
                        [](const DescriptorInterval& interval) {
                            return !interval.kept;
                        });
        if (!any_dropped) {
            continue;
        }
        changed = true;
        DescriptorSectionPrune prune;
        prune.section = section_index;
        prune.data = std::move(kept_data);
        prune.intervals = std::move(intervals);
        out.push_back(std::move(prune));
    }
    return true;
}

bool prune_exception_descriptors(std::span<const KroObject> objects, const GcPlan& plan,
                                 std::vector<KroObject>& pruned, bool& changed,
                                 std::string& error) {
    changed = false;
    DescriptorFormat format;
    if (!descriptor_format(objects.front().target_id, format)) {
        return true;
    }
    std::vector<ObjectPrune> prunes;
    for (std::size_t object_index = 0; object_index < objects.size(); ++object_index) {
        if (!plan.reachable[object_index]) {
            continue;
        }
        ObjectPrune object_prune;
        object_prune.object = object_index;
        if (!collect_descriptor_prune(objects[object_index], object_index, plan, format,
                                      changed, object_prune.sections, error)) {
            return false;
        }
        if (!object_prune.sections.empty()) {
            prunes.push_back(std::move(object_prune));
        }
    }
    if (!changed) {
        return true;
    }
    pruned.assign(objects.begin(), objects.end());
    for (const auto& object_prune : prunes) {
        auto& object = pruned[object_prune.object];
        for (const auto& section_prune : object_prune.sections) {
            auto& section = object.sections[section_prune.section];
            section.data = section_prune.data;
            section.size = section.data.size();
        }
        // Rebuild the object's relocations: rebase the ones inside kept records
        // and drop the ones inside pruned records.
        std::vector<KroRelocation> relocations;
        relocations.reserve(object.relocations.size());
        for (const auto& relocation : object.relocations) {
            const DescriptorSectionPrune* matching = nullptr;
            for (const auto& section_prune : object_prune.sections) {
                if (section_prune.section == relocation.section) {
                    matching = &section_prune;
                    break;
                }
            }
            if (matching == nullptr) {
                relocations.push_back(relocation);
                continue;
            }
            for (const auto& interval : matching->intervals) {
                if (relocation.offset < interval.begin ||
                    relocation.offset >= interval.end) {
                    continue;
                }
                if (interval.kept) {
                    KroRelocation rebased = relocation;
                    rebased.offset =
                        interval.new_begin + (relocation.offset - interval.begin);
                    relocations.push_back(rebased);
                }
                break;
            }
        }
        object.relocations = std::move(relocations);
    }
    return true;
}

bool parse_debug_id(std::string_view text, std::uint32_t& value) {
    if (text.empty()) {
        return false;
    }
    value = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value, 10);
    return result.ec == std::errc{} && result.ptr == text.data() + text.size();
}

// A record is attacker-controlled text: quote a bounded prefix in diagnostics so
// a malformed multi-kilobyte line does not bury the linker's message.
std::string quoted_record(std::string_view record) {
    constexpr std::size_t kMaxShown = 120;
    std::string shown(record.substr(0, std::min(record.size(), kMaxShown)));
    if (record.size() > kMaxShown) {
        shown += "...";
    }
    return "'" + shown + "'";
}

std::string object_label_for(std::span<const std::string> object_names, std::size_t index) {
    if (index < object_names.size() && !object_names[index].empty()) {
        return "object '" + object_names[index] + "'";
    }
    return "object " + std::to_string(index);
}

bool merge_debug_records(
    std::span<const KroObject> objects, const std::vector<bool>& reachable,
    const std::vector<std::vector<bool>>& section_reachable, bool gc_active,
    const std::vector<std::unordered_set<std::string>>& referenced_local_data,
    std::span<const std::string> object_names, std::string& merged, std::string& error) {
    merged.clear();
    error.clear();
    std::unordered_map<std::string, std::uint32_t> sources;
    std::vector<std::unordered_map<std::uint32_t, std::uint32_t>> remaps(objects.size());
    std::uint32_t next_source = 0;
    for (std::size_t object_index = 0; object_index < objects.size(); ++object_index) {
        // A collected object contributes no debug records: its code is not in
        // the image, so its functions, lines and variables would describe
        // addresses that do not exist.
        if (!reachable[object_index]) {
            continue;
        }
        const auto& object = objects[object_index];
        const auto section_kept = [&](std::uint32_t section) {
            return section < section_reachable[object_index].size() &&
                   section_reachable[object_index][section];
        };
        // The function record fields name a symbol (KR32/KR232) or a debug
        // identity/display name (KR216). Resolve each against the object's text
        // symbols and the F/K records that carry the function's begin label, so
        // a V/W/I record can be attributed to the text section that owns it.
        // This is only consulted when GC actually ran: with GC off every record
        // is merged exactly as before, which keeps the no-GC image byte-identical.
        std::unordered_map<std::string, std::uint32_t> text_symbol_sections;
        if (gc_active) {
            for (const KroSymbol& symbol : object.symbols) {
                if (symbol.section < object.sections.size() &&
                    object.sections[symbol.section].type == KroSectionType::Text) {
                    text_symbol_sections.try_emplace(symbol.name, symbol.section);
                }
            }
        }
        for (const auto& section : object.sections) {
            if (section.name != ".debug_info" || section.data.empty()) {
                continue;
            }
            std::vector<std::string> records;
            std::size_t position = 0;
            while (position < section.data.size()) {
                const auto begin = position;
                while (position < section.data.size() && section.data[position] != 0) {
                    ++position;
                }
                records.emplace_back(
                    reinterpret_cast<const char*>(section.data.data() + begin),
                    position - begin);
                if (position < section.data.size()) {
                    ++position;
                }
                if (records.back().empty()) {
                    records.pop_back();
                }
            }
            // Identity -> (any retained definition). Multiple definitions can
            // share a display name (KR216 clones); one retained definition keeps
            // the records addressable.
            std::unordered_map<std::string, bool> display_kept;
            std::unordered_map<std::string, bool> identity_kept;
            if (gc_active) {
                for (const std::string& record : records) {
                    if (record.rfind("F ", 0) == 0) {
                        std::istringstream stream(record);
                        std::string tag;
                        std::string display;
                        std::string start;
                        stream >> tag;
                        krc::debug::read_debug_name(stream, display);
                        stream >> start;
                        const auto found = text_symbol_sections.find(start);
                        const bool kept = found != text_symbol_sections.end() &&
                                          section_kept(found->second);
                        auto [entry, inserted] = display_kept.try_emplace(display, kept);
                        if (!inserted) {
                            entry->second = entry->second || kept;
                        }
                    } else if (record.rfind("K ", 0) == 0) {
                        std::istringstream stream(record);
                        std::string tag;
                        std::string function;
                        std::string name;
                        std::string parent;
                        std::string start;
                        stream >> tag >> function;
                        krc::debug::read_debug_name(stream, name);
                        stream >> parent >> start;
                        const auto found = text_symbol_sections.find(start);
                        const bool kept = found != text_symbol_sections.end() &&
                                          section_kept(found->second);
                        auto [entry, inserted] =
                            identity_kept.try_emplace(function, kept);
                        if (!inserted) {
                            entry->second = entry->second || kept;
                        }
                    }
                }
            }
            for (const std::string& record : records) {
                if (record.rfind("S ", 0) == 0) {
                    const auto id_end = record.find(' ', 2);
                    if (id_end == std::string::npos) {
                        merged += record;
                        merged.push_back('\0');
                        continue;
                    }
                    const auto path = record.substr(id_end + 1);
                    const auto found = sources.find(path);
                    std::uint32_t id = 0;
                    if (found == sources.end()) {
                        id = next_source++;
                        sources.emplace(path, id);
                    } else {
                        id = found->second;
                    }
                    std::uint32_t old_id = 0;
                    if (!parse_debug_id(std::string_view(record).substr(2, id_end - 2),
                                        old_id)) {
                        error = object_label_for(object_names, object_index) +
                                ": malformed .debug_info record " +
                                quoted_record(record) +
                                ": the source id is not a number";
                        return false;
                    }
                    remaps[object_index][old_id] = id;
                    merged += "S " + std::to_string(id) + " " + path;
                    merged.push_back('\0');
                    continue;
                }
                if (record.rfind("L ", 0) == 0) {
                    const auto label_end = record.find(' ', 2);
                    const auto id_end = label_end == std::string::npos
                                            ? std::string::npos
                                            : record.find(' ', label_end + 1);
                    if (label_end == std::string::npos || id_end == std::string::npos) {
                        merged += record;
                        merged.push_back('\0');
                        continue;
                    }
                    std::uint32_t old_id = 0;
                    if (!parse_debug_id(
                            std::string_view(record).substr(label_end + 1,
                                                            id_end - label_end - 1),
                            old_id)) {
                        error = object_label_for(object_names, object_index) +
                                ": malformed .debug_info record " +
                                quoted_record(record) +
                                ": the source id is not a number";
                        return false;
                    }
                    const auto mapped = remaps[object_index].find(old_id);
                    const auto new_id = mapped == remaps[object_index].end() ? old_id
                                                                             : mapped->second;
                    merged += record.substr(0, label_end + 1) + std::to_string(new_id) +
                              record.substr(id_end);
                    merged.push_back('\0');
                    continue;
                }
                // A local static the retained code never references stays in
                // the monolithic data section, but its G record names data the
                // program cannot reach. Exported globals stay: a debugger may
                // inspect them by name even when the program never reads them.
                if (gc_active && record.rfind("G ", 0) == 0) {
                    std::istringstream stream(record);
                    std::string tag;
                    std::string name;
                    std::string label;
                    std::string type;
                    std::string size;
                    stream >> tag >> name >> label >> type >> size;
                    const auto find_symbol = [&](const std::string& symbol_name)
                        -> const KroSymbol* {
                        for (const KroSymbol& symbol : object.symbols) {
                            if (symbol.name == symbol_name) {
                                return &symbol;
                            }
                        }
                        return nullptr;
                    };
                    const KroSymbol* symbol = find_symbol(label);
                    if (symbol == nullptr) {
                        symbol = find_symbol(name);
                    }
                    if (symbol != nullptr &&
                        symbol->binding == KroSymbolBinding::Local &&
                        symbol->section < object.sections.size()) {
                        const auto type_kind = object.sections[symbol->section].type;
                        if ((type_kind == KroSectionType::Data ||
                             type_kind == KroSectionType::Bss ||
                             type_kind == KroSectionType::Rodata) &&
                            object_index < referenced_local_data.size()) {
                            const auto& references =
                                referenced_local_data[object_index];
                            if (references.find(name) == references.end() &&
                                references.find(label) == references.end()) {
                                continue;
                            }
                        }
                    }
                }
                // V/W/I records name the function whose frame slots they
                // describe. When GC removed that function's text section, its
                // variable records would describe a frame that never exists:
                // drop them even though the object itself is still present.
                if (gc_active && record.size() > 2 && record[1] == ' ' &&
                    (record[0] == 'V' || record[0] == 'W' || record[0] == 'I')) {
                    std::string tag;
                    std::string function;
                    std::istringstream stream(record);
                    stream >> tag >> function;
                    if (!function.empty()) {
                        bool drop = false;
                        const auto symbol = text_symbol_sections.find(function);
                        if (symbol != text_symbol_sections.end()) {
                            drop = !section_kept(symbol->second);
                        } else if (const auto identity = identity_kept.find(function);
                                   identity != identity_kept.end()) {
                            drop = !identity->second;
                        } else if (const auto display = display_kept.find(function);
                                   display != display_kept.end()) {
                            drop = !display->second;
                        }
                        // A record naming no known function is left alone: a
                        // hand-written bridge may not carry F/K records at all.
                        if (drop) {
                            continue;
                        }
                    }
                }
                merged += record;
                merged.push_back('\0');
            }
        }
    }
    return true;
}

bool link_objects_impl(std::span<const KroObject> objects, const LinkOptions& options,
                       const GcPlan* gc_plan, LinkedImage& image, std::string& error);

}  // namespace

bool link_objects(std::span<const KroObject> objects, const LinkOptions& options,
                  LinkedImage& image, std::string& error) {
    image = LinkedImage{};
    if (objects.empty()) {
        error = "linker requires at least one object";
        return false;
    }
    const auto& first = objects.front();
    for (const auto& object : objects) {
        if (object.target_id != first.target_id) {
            error = "objects have different target IDs";
            return false;
        }
        if (object.abi_version != first.abi_version) {
            error = "objects have different ABI versions";
            return false;
        }
        if (object.pointer_width != first.pointer_width) {
            error = "objects have different pointer widths";
            return false;
        }
        if (object.endianness != first.endianness) {
            error = "objects have different endianness";
            return false;
        }
    }

    if (!options.gc_sections) {
        return link_objects_impl(objects, options, nullptr, image, error);
    }
    GcPlan plan;
    if (!compute_gc_plan(objects, options, plan, error)) {
        return false;
    }
    // Descriptor pruning rewrites `.cpp_except` in a copy, so the objects the
    // layout sees already carry only the records whose functions survived.
    std::vector<KroObject> pruned_objects;
    bool pruned = false;
    if (!prune_exception_descriptors(objects, plan, pruned_objects, pruned, error)) {
        return false;
    }
    std::span<const KroObject> effective = objects;
    if (pruned) {
        effective = pruned_objects;
    }
    return link_objects_impl(effective, options, &plan, image, error);
}

namespace {

bool link_objects_impl(std::span<const KroObject> objects, const LinkOptions& options,
                       const GcPlan* gc_plan, LinkedImage& image, std::string& error) {
    const auto& first = objects.front();
    image.gc_sections = gc_plan != nullptr;

    struct OutputSection {
        std::string name;
        KroSectionType type;
        std::uint16_t flags;
        std::uint64_t alignment;
        std::vector<std::uint8_t> data;
        std::uint64_t size;
    };
    std::vector<OutputSection> sections;
    std::unordered_map<std::string, std::size_t> section_index;
    std::vector<std::vector<std::uint32_t>> offsets(objects.size());

    // Section-level garbage collection. Reachability is over sections and was
    // resolved before layout; with GC off every section is laid out. The plan's
    // object and section indices match the (possibly descriptor-pruned) inputs.
    std::vector<std::vector<bool>> section_reachable(objects.size());
    std::vector<bool> reachable(objects.size(), gc_plan == nullptr);
    for (std::size_t object_index = 0; object_index < objects.size(); ++object_index) {
        if (gc_plan == nullptr) {
            section_reachable[object_index].assign(
                objects[object_index].sections.size(), true);
        } else {
            reachable[object_index] = gc_plan->reachable[object_index];
            section_reachable[object_index] =
                gc_plan->section_reachable[object_index];
        }
    }

    for (std::size_t object_index = 0; object_index < objects.size(); ++object_index) {
        const auto& object = objects[object_index];
        offsets[object_index].assign(object.sections.size(), 0);
        if (!reachable[object_index]) {
            continue;
        }
        for (std::size_t index = 0; index < object.sections.size(); ++index) {
            if (!section_reachable[object_index][index]) {
                continue;
            }
            const auto& section = object.sections[index];
            auto found = section_index.find(section.name);
            if (found == section_index.end()) {
                OutputSection output;
                output.name = section.name;
                output.type = section.type;
                output.flags = section.flags;
                output.alignment = std::max<std::uint64_t>(1, section.alignment);
                output.data.clear();
                output.size = 0;
                found = section_index.emplace(section.name, sections.size()).first;
                sections.push_back(std::move(output));
            }
            auto& output = sections[found->second];
            if (output.type != section.type) {
                error = "section '" + section.name + "' has conflicting types";
                return false;
            }
            output.alignment = std::max(output.alignment, section.alignment);
            if (section.type == KroSectionType::Bss) {
                // Each object's uninitialized data is appended, not overlaid:
                // two objects that both define a BSS symbol must get distinct
                // addresses or one silently aliases the other.
                const auto offset = static_cast<std::uint32_t>(
                    align_up(output.size, std::max<std::uint64_t>(1, section.alignment)));
                offsets[object_index][index] = offset;
                output.size = offset + section.size;
            } else {
                const auto offset = static_cast<std::uint32_t>(
                    align_up(output.data.size(), std::max<std::uint64_t>(1, section.alignment)));
                output.data.resize(static_cast<std::size_t>(offset));
                output.data.insert(output.data.end(), section.data.begin(), section.data.end());
                output.size = output.data.size();
                offsets[object_index][index] = offset;
            }
        }
    }

    const auto debug_section = section_index.find(".debug_info");
    if (debug_section != section_index.end()) {
        static const std::vector<std::unordered_set<std::string>> no_local_data_refs;
        const auto& local_data_refs =
            gc_plan != nullptr ? gc_plan->referenced_local_data : no_local_data_refs;
        std::string merged;
        std::string merge_error;
        if (!merge_debug_records(objects, reachable, section_reachable,
                                 gc_plan != nullptr, local_data_refs,
                                 options.object_names, merged, merge_error)) {
            error = std::move(merge_error);
            return false;
        }
        auto& output = sections[debug_section->second];
        output.data.assign(merged.begin(), merged.end());
        output.size = output.data.size();
    }

    std::vector<std::size_t> order(sections.size());
    for (std::size_t index = 0; index < order.size(); ++index) {
        order[index] = index;
    }
    std::sort(order.begin(), order.end(), [&](std::size_t left, std::size_t right) {
        const auto left_priority = section_priority(sections[left].type);
        const auto right_priority = section_priority(sections[right].type);
        if (left_priority != right_priority) {
            return left_priority < right_priority;
        }
        return sections[left].name < sections[right].name;
    });

    std::uint64_t cursor = options.base;
    for (const auto index : order) {
        auto& section = sections[index];
        LinkedSection output;
        output.name = section.name;
        output.type = section.type;
        output.flags = section.flags;
        output.alignment = section.alignment;
        output.data = section.data;
        output.size = section.size;
        // Debug data lives in the container, not in the load image. Advancing
        // the cursor past it would make every following address depend on how
        // much debug information a translation unit happened to carry, and the
        // merged `.debug_info` for a runtime can overflow a 16-bit relocation.
        // `__heap_start` must stay the byte after the loaded image as well.
        if ((section.flags & 0x0001u) == 0) {
            output.address = 0;
        } else {
            const auto placement = options.section_addresses.find(section.name);
               const auto requested = placement == options.section_addresses.end()
                                          ? cursor
                                          : placement->second;
               cursor = align_up(requested, std::max<std::uint64_t>(1, section.alignment));
               // A placement below the image base gives the flat image a negative
               // section offset; reject it where the placement is known rather than
               // let flatten() compute a wrapped offset and copy out of bounds (L2).
               if (cursor < options.base) {
                   error = "section '" + section.name +
                           "' is placed below the image base";
                   return false;
               }
               if (section.size > std::numeric_limits<std::uint64_t>::max() - cursor) {
                   error = "section '" + section.name + "' address range wraps";
                   return false;
               }
               output.address = cursor;
               cursor += section.size;
        }
        image.sections.push_back(std::move(output));
    }
    image.base = options.base;
    image.target_id = first.target_id;

    std::vector<std::uint32_t> output_section_for(objects.size());
    for (std::size_t object_index = 0; object_index < objects.size(); ++object_index) {
        if (!reachable[object_index]) {
            continue;
        }
        for (std::size_t index = 0; index < objects[object_index].sections.size(); ++index) {
            if (!section_reachable[object_index][index]) {
                continue;
            }
            const auto& name = objects[object_index].sections[index].name;
            const auto found = section_index.find(name);
            if (found == section_index.end()) {
                error = "internal linker section lookup failed";
                return false;
            }
            static_cast<void>(found);
        }
    }

    // Map each source section to its merged section index and final address.
    std::vector<std::vector<std::uint32_t>> source_section(objects.size());
    for (std::size_t object_index = 0; object_index < objects.size(); ++object_index) {
        if (!reachable[object_index]) {
            continue;
        }
        source_section[object_index].resize(objects[object_index].sections.size());
        for (std::size_t index = 0; index < objects[object_index].sections.size(); ++index) {
            if (!section_reachable[object_index][index]) {
                continue;
            }
            const auto& name = objects[object_index].sections[index].name;
            const auto found = section_index.find(name);
            std::size_t output_index = 0;
            for (std::size_t candidate = 0; candidate < image.sections.size(); ++candidate) {
                if (image.sections[candidate].name == name) {
                    output_index = candidate;
                    break;
                }
            }
            static_cast<void>(found);
            source_section[object_index][index] = static_cast<std::uint32_t>(output_index);
        }
    }

    // Each object's `.text` starts where its merged section placed its bytes.
    // `offsets` already carries the per-object alignment, so the final address
    // is the output section's address plus that offset.
    image.object_text_addresses.assign(objects.size(), 0);
    for (std::size_t object_index = 0; object_index < objects.size(); ++object_index) {
        if (!reachable[object_index]) {
            continue;
        }
        for (std::size_t index = 0; index < objects[object_index].sections.size();
             ++index) {
            const auto& section = objects[object_index].sections[index];
            // A `.text` section the section GC collected has no place in the
            // image; its `source_section` entry is still 0, so without this
            // check the address pointed at output section 0 instead of 0.
            if (!section_reachable[object_index][index]) {
                continue;
            }
            if (section.name != ".text" || section.type != KroSectionType::Text) {
                continue;
            }
            const auto output_section = source_section[object_index][index];
            image.object_text_addresses[object_index] =
                image.sections[output_section].address + offsets[object_index][index];
            break;
        }
    }

    struct Definition {
        std::uint64_t address;
        bool weak;
        std::size_t object;
    };
    std::unordered_map<std::string, Definition> definitions;
    for (std::size_t object_index = 0; object_index < objects.size(); ++object_index) {
        if (!reachable[object_index]) {
            continue;
        }
        const auto& object = objects[object_index];
        for (const auto& symbol : object.symbols) {
            if (symbol.section == kUndefinedSection) {
                continue;
            }
            if (symbol.section >= object.sections.size()) {
                error = "symbol '" + symbol.name + "' has an invalid section";
                return false;
            }
            if (symbol.binding == KroSymbolBinding::Local) {
                continue;
            }
            if (!section_reachable[object_index][symbol.section]) {
                continue;
            }
            const auto output_section = source_section[object_index][symbol.section];
            const auto address = image.sections[output_section].address +
                                 offsets[object_index][symbol.section] + symbol.value;
            const bool weak = symbol.binding == KroSymbolBinding::Weak;
            const auto found = definitions.find(symbol.name);
            if (found != definitions.end()) {
                if (!found->second.weak && !weak) {
                    error = "duplicate symbol '" + symbol.name + "'";
                    return false;
                }
                if (found->second.weak && !weak) {
                    definitions[symbol.name] = {address, false, object_index};
                }
                continue;
            }
            definitions.emplace(symbol.name, Definition{address, weak, object_index});
        }
    }

    for (std::size_t object_index = 0; object_index < objects.size(); ++object_index) {
        if (!reachable[object_index]) {
            continue;
        }
        const auto& object = objects[object_index];
        for (std::size_t symbol_index = 0; symbol_index < object.symbols.size(); ++symbol_index) {
            const auto& symbol = object.symbols[symbol_index];
            if (symbol.section == kUndefinedSection) {
                continue;
            }
            if (symbol.section >= object.sections.size()) {
                continue;
            }
            if (!section_reachable[object_index][symbol.section]) {
                continue;
            }
            const auto output_section = source_section[object_index][symbol.section];
            LinkedSymbol linked;
            linked.name = symbol.name;
            linked.value = image.sections[output_section].address +
                           offsets[object_index][symbol.section] + symbol.value;
            linked.size = symbol.size;
            linked.section = output_section;
            linked.binding = symbol.binding;
            linked.type = symbol.type;
            image.symbols.push_back(std::move(linked));
        }
    }

    std::uint64_t image_end = options.base;
    for (const auto& section : image.sections) {
        if (section.type == KroSectionType::Debug) {
            continue;
        }
        image_end = std::max(image_end, section.address + section.size);
    }
    std::uint64_t eh_start = 0;
    std::uint64_t eh_end = 0;
    std::uint64_t init_start = 0;
    std::uint64_t init_end = 0;
    std::uint64_t fini_start = 0;
    std::uint64_t fini_end = 0;
    for (const auto& section : image.sections) {
        if (section.name == ".cpp_except") {
            eh_start = section.address;
            eh_end = section.address + section.size;
        }
        if (section.name == ".init_array") {
            init_start = section.address;
            init_end = section.address + section.size;
        }
        if (section.name == ".fini_array") {
            fini_start = section.address;
            fini_end = section.address + section.size;
        }
    }
    const bool narrow = objects.front().target_id ==
                        kROTargetId(target::TargetId::Kr216);
    // The heap starts at the end of the loaded image, aligned to the target's
    // allocation unit: 8 on KR32, and the 2-byte word on the IP16 targets. A
    // different alignment here moved the value libc's `.data` embeds, so a
    // krc-built image differed from the reference by one word.
    const auto heap_start = align_up(image_end, narrow ? 2 : (objects.front().target_id == 5 ? 4 : 8));
    // KR32 sits above a 64 KiB window at 0x08000000; IP16 has a 64 KiB address
    // space whose RAM ends below the memory-mapped I/O window.
    std::uint64_t stack_top = 0x08010000;
    std::uint64_t stack_limit = stack_top - 0x10000;
    if (narrow) {
        stack_top = 0xF000;
        stack_limit = 0xE000;
    } else if (objects.front().target_id == 5) {
        // KR232: the stack grows down from the top of the image's RAM window and
        // the heap grows up from the end of the image, so the 64 KiB below the
        // stack top is reserved for the stack and the heap stops at its limit.
        // A kernel image starts at reset SP 0x08000000 (top of kernel RAM); a
        // user image is linked at 0x08000000 and runs on a user stack the kernel
        // places at the top of the 128 MiB user RAM window.
        if (options.base == 0x08000000) {
            stack_top = 0x10000000;
            stack_limit = stack_top - 0x10000;
        } else {
            stack_top = 0x08000000;
            stack_limit = stack_top - 0x10000;
        }
    }
    const std::pair<std::string, std::uint64_t> synthetic[] = {
        {"__heap_start", heap_start},
        {"__heap_end", stack_limit},
        {"__stack_top", stack_top},
        {"__stack_limit", stack_limit},
        {"__krc_eh_start", eh_start},
        {"__krc_eh_end", eh_end},
        {"__init_array_start", init_start},
        {"__init_array_end", init_end},
        {"__fini_array_start", fini_start},
        {"__fini_array_end", fini_end},
    };
    for (const auto& [name, address] : synthetic) {
        if (definitions.find(name) != definitions.end()) {
            continue;
        }
        definitions.emplace(name, Definition{address, false, 0});
        LinkedSymbol linked;
        linked.name = name;
        linked.value = address;
        linked.section = 0;
        linked.binding = KroSymbolBinding::Global;
        linked.type = KroSymbolType::NoType;
        image.symbols.push_back(std::move(linked));
    }

    const auto resolve = [&](std::size_t object_index, std::uint32_t symbol_index,
                             std::uint64_t& address) -> bool {
        if (symbol_index >= objects[object_index].symbols.size()) {
            error = "relocation references an invalid symbol";
            return false;
        }
        const auto& symbol = objects[object_index].symbols[symbol_index];
        if (symbol.section != kUndefinedSection) {
            if (symbol.section >= objects[object_index].sections.size()) {
                error = "defined symbol has an invalid section";
                return false;
            }
            // A Local symbol is invisible to the other objects, so the canonical
            // table cannot hold it and the referencing object's own address is
            // the only meaning it can have.
            if (symbol.binding == KroSymbolBinding::Local) {
                const auto output_section =
                    source_section[object_index][symbol.section];
                address = image.sections[output_section].address +
                          offsets[object_index][symbol.section] + symbol.value;
                return true;
            }
            // A Global or Weak definition resolves through the same canonical
            // table an undefined reference uses. Binding the referencing
            // object's own copy would give a duplicate weak definition a second
            // address, and each object would then bind its own copy - two
            // typeinfo pointers for one type, so a throw and a catch in
            // different objects never match (krc_run_cross_tu_kr232).
        }
        const auto found = definitions.find(symbol.name);
        if (found == definitions.end()) {
            if (symbol.section != kUndefinedSection) {
                // The only way a visible definition reaches this point is that
                // section GC dropped its section, which keeps it out of
                // `definitions`. Failing loudly matches the undefined case; the
                // alternative would bind an address the image does not contain.
                error = "symbol '" + symbol.name +
                        "' is defined but has no address in the image";
                return false;
            }
            if (symbol.binding == KroSymbolBinding::Weak) {
                // GNU ld resolves a reference to an undefined weak symbol to
                // zero; erroring made weak fallbacks unlinkable.
                address = 0;
                return true;
            }
            error = "undefined symbol '" + symbol.name + "'";
            return false;
        }
        // Synthetic symbols such as `__heap_start` exist only in `definitions`,
        // so a reference to one takes this path whether or not an object also
        // defines a symbol of that name.
        address = found->second.address;
        return true;
    };

    for (std::size_t object_index = 0; object_index < objects.size(); ++object_index) {
        if (!reachable[object_index]) {
            continue;
        }
        const auto& object = objects[object_index];
        for (const auto& relocation : object.relocations) {
            if (relocation.section >= object.sections.size()) {
                error = "relocation has an invalid section";
                return false;
            }
            if (!section_reachable[object_index][relocation.section]) {
                continue;
            }
            std::uint64_t target = 0;
            if (!resolve(object_index, relocation.symbol, target)) {
                return false;
            }
            const auto output_section = source_section[object_index][relocation.section];
            auto& section = image.sections[output_section];
            const auto& relocation_source = object.sections[relocation.section];
            if (relocation_source.type == KroSectionType::Bss) {
                error = "relocation cannot target bss";
                return false;
            }
            // Bound the patch against the *source* section, not only the merged
            // output section: an offset past this object's contribution used to
            // patch the next object's bytes, and a wrapping offset defeated the
            // merged-section size check (M-31).
            if (relocation.offset > relocation_source.size ||
                relocation.width > relocation_source.size - relocation.offset) {
                error = "relocation at offset " + std::to_string(relocation.offset) +
                        " width " + std::to_string(relocation.width) +
                        " is outside source section '" + relocation_source.name + "'";
                return false;
            }
            const auto offset = static_cast<std::size_t>(
                offsets[object_index][relocation.section] + relocation.offset);
            // A relocation type fixes its width. Rejecting a mismatch here keeps a
            // malformed object from patching the wrong number of bytes
            // (documentation audit A16b).
            std::uint8_t expected_width = 0;
            switch (relocation.type) {
                case KroRelocationType::Abs8:
                case KroRelocationType::PcRel8:
                    expected_width = 1;
                    break;
                case KroRelocationType::Abs16:
                case KroRelocationType::PcRel16:
                    expected_width = 2;
                    break;
                case KroRelocationType::Abs32:
                case KroRelocationType::PcRel32:
                case KroRelocationType::Kr32Abs32:
                    expected_width = 4;
                    break;
                case KroRelocationType::Abs64:
                case KroRelocationType::PcRel64:
                    expected_width = 8;
                    break;
            }
            if (expected_width == 0 || relocation.width != expected_width) {
                error = "relocation width does not match its type";
                return false;
            }
            std::uint64_t value = target + relocation.addend;
            if (relocation.type == KroRelocationType::PcRel32 ||
                relocation.type == KroRelocationType::PcRel64 ||
                relocation.type == KroRelocationType::PcRel16 ||
                relocation.type == KroRelocationType::PcRel8) {
                value -= section.address + offset;
            }
            const bool pc_relative = relocation.type == KroRelocationType::PcRel32 ||
                                     relocation.type == KroRelocationType::PcRel64 ||
                                     relocation.type == KroRelocationType::PcRel16 ||
                                     relocation.type == KroRelocationType::PcRel8;
            if (!write_value(section.data, offset, value, relocation.width, pc_relative,
                             section.name, object.symbols[relocation.symbol].name, error)) {
                return false;
            }
        }
    }

    const auto entry = definitions.find(options.entry_symbol);
    if (entry == definitions.end()) {
        error = "entry symbol '" + options.entry_symbol + "' is not defined";
        return false;
    }
    image.entry = entry->second.address;
    return true;
}

}  // namespace

bool attach_kdbg(LinkedImage& image, std::string& error) {
    return attach_kdbg(image, std::string{}, std::span<const frontend::RecordedPathMap>{},
                       error);
}

bool attach_kdbg(LinkedImage& image, const std::string& source_root,
                 std::string& error) {
    return attach_kdbg(image, source_root, std::span<const frontend::RecordedPathMap>{},
                       error);
}

bool attach_kdbg(LinkedImage& image, const std::string& source_root,
                 std::span<const frontend::RecordedPathMap> path_maps,
                 std::string& error) {
    const auto debug_section =
        std::find_if(image.sections.begin(), image.sections.end(),
                     [](const LinkedSection& section) {
                         return section.name == ".debug_info";
                     });
    if (debug_section == image.sections.end()) {
        return true;
    }

    std::unordered_map<std::string, std::uint32_t> symbols;
    for (const auto& symbol : image.symbols) {
        symbols.emplace(symbol.name, static_cast<std::uint32_t>(symbol.value));
    }

    debug::KdbgImage kdbg;
    kdbg.target_id = image.target_id;
    kdbg.abi_version = 1;
    // KDBG selects its 64-bit records from this byte width; a 16-bit target that
    // recorded 4 would have every address read as four bytes (audit A17c).
    kdbg.pointer_width =
        (image.target_id == 4) ? std::uint8_t{2} : std::uint8_t{4};
    // The payload's addresses are absolute in the image's load space, and an
    // image is mapped at its section addresses rather than relocated. Recording
    // the base lets a reader reject a payload built for a different image
    // instead of placing breakpoints at addresses that mean nothing.
    //
    // kr232 is the exception: its kernel image is linked above the vector table
    // (base 0x200) while the container records base 0, so the payload must record
    // the container's base and not the link address.
    if (image.target_id == 5) {
        kdbg.image_base = image.base == 0x08000000u ? 0x08000000u : 0;
    } else {
        kdbg.image_base = image.base;
    }
    kdbg.compiler = "krc";
    std::unordered_map<std::string, std::size_t> type_index;
    const auto ensure_type = [&](const std::string& name, std::uint32_t size,
                                 const std::string& kind) -> debug::KdbgType& {
        const auto found = type_index.find(name);
        if (found != type_index.end()) {
            return kdbg.types[found->second];
        }
        type_index.emplace(name, kdbg.types.size());
        debug::KdbgType type;
        type.name = name;
        type.size = size;
        type.kind = kind;
        kdbg.types.push_back(std::move(type));
        return kdbg.types.back();
    };

    const std::string_view data(
        reinterpret_cast<const char*>(debug_section->data.data()), debug_section->data.size());
    std::size_t position = 0;
    while (position < data.size()) {
        const auto end = data.find('\0', position);
        const auto record = data.substr(position, end == std::string_view::npos
                                                     ? data.size() - position
                                                     : end - position);
        position = end == std::string_view::npos ? data.size() : end + 1;
        if (record.empty()) {
            continue;
        }
        std::istringstream stream{std::string(record)};
        std::string tag;
        stream >> tag;
        if (tag == "S") {
            debug::KdbgSource source;
            stream >> source.id >> source.path;
            // Only an absolute path can be "under" a root or a map, and a path
            // that is already relative is portable as it stands. Skipping it is
            // what lets this link-time rewrite compose with the compile-time one
            // (ADR 0020): the compiler has already made the path relative, so this
            // pass sees it as done and does not rewrite it against the working
            // directory.
            if (!source.path.empty() &&
                std::filesystem::path(source.path).is_absolute()) {
                // The sysroot/header maps come first: an external root mapped to
                // a token is portable whatever enclosing root the build tree
                // lives under. A record no map matches falls through to the
                // historical root rewrite below, whose relative-root tolerance
                // this stage keeps.
                const auto mapped_path = frontend::rewrite_recorded_path(
                    std::string{}, path_maps, source.path);
                const bool mapped = mapped_path != source.path;
                if (mapped) {
                    source.path = mapped_path;
                }
                if (!mapped && !source_root.empty()) {
                    const std::filesystem::path path(source.path);
                    const std::filesystem::path root(source_root);
                    std::error_code ec;
                    const auto relative = std::filesystem::relative(path, root, ec);
                    const auto relative_text = relative.generic_string();
                    if (!ec && !relative.empty() &&
                        relative_text.rfind("../", 0) != 0) {
                        source.path = relative_text;
                    }
                }
            }
            kdbg.sources.push_back(std::move(source));
        } else if (tag == "L") {
            std::string label;
            debug::KdbgLine line;
            stream >> label >> line.source >> line.line >> line.column;
            int breakable = 1;
            if (stream >> breakable) {
                line.breakable = breakable != 0;
            }
            const auto found = symbols.find(label);
            if (found != symbols.end()) {
                line.address = found->second;
                kdbg.lines.push_back(line);
            }
        } else if (tag == "F") {
            debug::KdbgFunction function;
            std::string start;
            std::string finish;
            // The display name may be quoted (`"S::operator bool"`).
            krc::debug::read_debug_name(stream, function.name);
            stream >> start >> finish >> function.frame >> function.type;
            const auto start_found = symbols.find(start);
            const auto end_found = symbols.find(finish);
            if (start_found != symbols.end() && end_found != symbols.end()) {
                function.start = start_found->second;
                function.end = end_found->second;
                kdbg.functions.push_back(std::move(function));
            }
        } else if (tag == "G") {
            debug::KdbgSymbol symbol;
            std::string label;
            stream >> symbol.name >> label >> symbol.type >> symbol.size;
            const auto found = symbols.find(label);
            if (found != symbols.end()) {
                symbol.address = found->second;
                kdbg.symbols.push_back(std::move(symbol));
            }
        } else if (tag == "V") {
            debug::KdbgVariable variable;
            stream >> variable.function >> variable.name >> variable.offset >>
                variable.type >> variable.size;
            kdbg.variables.push_back(std::move(variable));
        } else if (tag == "I") {
            // v1.2: the frame slot holds the address of the object. Payload shape
            // matches V; the record's tag is what makes an older reader skip it.
            debug::KdbgVariable variable;
            stream >> variable.function >> variable.name >> variable.offset >>
                variable.type >> variable.size;
            kdbg.indirect_variables.push_back(std::move(variable));
        } else if (tag == "T") {
            std::string name;
            std::uint32_t size = 0;
            stream >> name >> size;
            ensure_type(name, size, "builtin");
        } else if (tag == "C") {
            std::string name;
            std::uint32_t size = 0;
            std::string base;
            stream >> name >> size;
            stream >> base;
            auto& type = ensure_type(name, size, "struct");
            type.kind = "struct";
            if (type.size == 0) {
                type.size = size;
            }
            if (!base.empty() && base != "-") {
                type.base = base;
            }
        } else if (tag == "P") {
            // A register-held variable over a half-open range. The spelling is
            // KR32's; no krc path emits one until promotion lands (ADR 0052).
            debug::KdbgLocation location;
            std::string reg;
            std::string start_label;
            std::string end_label;
            stream >> location.function >> location.name >> reg >> start_label >>
                end_label;
            const auto start_found = symbols.find(start_label);
            const auto end_found = symbols.find(end_label);
            if (!reg.empty() && start_found != symbols.end() &&
                end_found != symbols.end()) {
                location.fp = reg[0] == 'F' || reg[0] == 'f';
                location.reg = static_cast<std::uint16_t>(
                    std::strtoul(reg.c_str() + 1, nullptr, 10));
                location.start = start_found->second;
                location.end = end_found->second;
                kdbg.locations.push_back(std::move(location));
            }
        } else if (tag == "K") {
            debug::KdbgScope scope;
            std::string parent;
            std::string start_label;
            std::string end_label;
            stream >> scope.function;
            krc::debug::read_debug_name(stream, scope.name);
            stream >> parent >> start_label >> end_label;
            const auto start_found = symbols.find(start_label);
            const auto end_found = symbols.find(end_label);
            if (start_found != symbols.end() && end_found != symbols.end()) {
                if (parent != "-") {
                    scope.parent = parent;
                }
                scope.start = start_found->second;
                scope.end = end_found->second;
                kdbg.scopes.push_back(std::move(scope));
            }
        } else if (tag == "W") {
            debug::KdbgVarInfo info;
            std::string kind;
            std::string scope;
            std::string flags;
            stream >> info.function >> info.name >> kind;
            // KR216's scope is the function's display name, which may be quoted.
            krc::debug::read_debug_name(stream, scope);
            stream >> flags;
            if (kind == "param" || kind == "local" || kind == "static") {
                info.kind = kind == "param" ? debug::KdbgVariableKind::Parameter
                            : kind == "static" ? debug::KdbgVariableKind::Static
                                               : debug::KdbgVariableKind::Local;
                if (scope != "-") {
                    info.scope = scope;
                }
                info.flags = static_cast<std::uint16_t>(
                    std::strtoul(flags.c_str(), nullptr, 0));
                kdbg.variable_info.push_back(std::move(info));
            }
        } else if (tag == "A") {
            std::string name;
            std::string element;
            std::uint32_t count = 0;
            stream >> name >> element >> count;
            auto& type = ensure_type(name, 0, "array");
            type.kind = "array";
            type.element = element;
            type.element_count = count;
        } else if (tag == "R") {
            std::string name;
            std::string target;
            stream >> name >> target;
            auto& type = ensure_type(name, 0, "pointer");
            type.kind = "pointer";
            type.target = target;
        } else if (tag == "M") {
            std::string type_name;
            debug::KdbgMember member;
            stream >> type_name >> member.name >> member.offset >> member.type >> member.size;
            auto& type = ensure_type(type_name, 0, "struct");
            type.kind = "struct";
            // Every object that uses a record emits its member records, so the
            // merged payload would carry each member once per translation unit.
            const bool duplicate =
                std::any_of(type.members.begin(), type.members.end(),
                            [&member](const debug::KdbgMember& existing) {
                                return existing.name == member.name;
                            });
            if (!duplicate) {
                type.members.push_back(std::move(member));
            }
        }
    }

    // A weak or inline function is lowered into every translation unit that sees
    // it, and each unit's bridge carries F/V records for its own copy. Before the
    // bridge labels became per-object, every one of those F records resolved its
    // start to the winning definition and its end to the emitting object's label,
    // producing stale or reversed spans; now a repeated record is repeated only
    // when both its display name and its start address match, so the tightest end
    // is the definition's own. Variable rows are keyed by function and name: a
    // duplicated copy differs only in the losing object's frame layout, and the
    // first (link order) is the definition's.
    {
        std::map<std::pair<std::string, std::uint64_t>, std::size_t> function_index;
        std::vector<debug::KdbgFunction> functions;
        functions.reserve(kdbg.functions.size());
        for (debug::KdbgFunction& function : kdbg.functions) {
            if (function.end <= function.start) {
                continue;
            }
            const auto key = std::make_pair(function.name, function.start);
            const auto found = function_index.find(key);
            if (found == function_index.end()) {
                function_index.emplace(key, functions.size());
                functions.push_back(std::move(function));
            } else if (function.end < functions[found->second].end) {
                functions[found->second].end = function.end;
            }
        }
        kdbg.functions = std::move(functions);
    }
    {
        std::set<std::pair<std::string, std::string>> seen;
        std::vector<debug::KdbgVariable> variables;
        variables.reserve(kdbg.variables.size());
        for (debug::KdbgVariable& variable : kdbg.variables) {
            if (!seen.emplace(variable.function, variable.name).second) {
                continue;
            }
            variables.push_back(std::move(variable));
        }
        kdbg.variables = std::move(variables);

        // v1.2 indirect variables are deduplicated on the same key: a weak
        // function's losing copy contributes another row for the same source
        // variable.
        std::vector<debug::KdbgVariable> indirect;
        indirect.reserve(kdbg.indirect_variables.size());
        for (debug::KdbgVariable& variable : kdbg.indirect_variables) {
            if (!seen.emplace(variable.function, variable.name).second) {
                continue;
            }
            indirect.push_back(std::move(variable));
        }
        kdbg.indirect_variables = std::move(indirect);

        std::set<std::pair<std::string, std::string>> seen_info;
        std::vector<debug::KdbgVarInfo> variable_info;
        variable_info.reserve(kdbg.variable_info.size());
        for (debug::KdbgVarInfo& info : kdbg.variable_info) {
            if (!seen_info.emplace(info.function, info.name).second) {
                continue;
            }
            variable_info.push_back(std::move(info));
        }
        kdbg.variable_info = std::move(variable_info);
    }
    {
        // A data symbol two objects define from identical text resolves to the
        // same name and address; one record is enough.
        std::set<std::pair<std::string, std::uint64_t>> seen;
        std::vector<debug::KdbgSymbol> unique_symbols;
        unique_symbols.reserve(kdbg.symbols.size());
        for (debug::KdbgSymbol& symbol : kdbg.symbols) {
            if (!seen.emplace(symbol.name, symbol.address).second) {
                continue;
            }
            unique_symbols.push_back(std::move(symbol));
        }
        kdbg.symbols = std::move(unique_symbols);
    }

    // A line label sits before the instruction it describes. When a peephole
    // removes that instruction — an -O1 jump to the next label, for example —
    // the label can resolve to the function's end address. A function range is
    // half-open, so such a line belongs to no function and no consumer can
    // place a breakpoint at it; dropping it keeps the image's line table
    // coherent without changing any executable byte.
    std::erase_if(kdbg.lines, [&](const debug::KdbgLine& line) {
        return std::none_of(kdbg.functions.begin(), kdbg.functions.end(),
                            [&](const debug::KdbgFunction& function) {
                                return line.address >= function.start &&
                                       line.address < function.end;
                            });
    });

    // A payload that carries a v1.2 record declares minor 2; one that does not
    // stays v1.1 so a consumer that requires only v1.1 records is not told
    // "newer KDBG" for an image that has none of the new records.
    kdbg.minor_version = kdbg.indirect_variables.empty() ? 1 : 2;

    // GC leaves some retained debug detail that names only collected behavior:
    // repeated line records for the same statement in one function, sources
    // whose only lines were collected, and types no retained function, variable
    // or global names. All three are trimmed only on a GC link; with GC off the
    // KDBG bytes stay what the producer emitted.
    if (image.gc_sections) {
        // Keep one line record per contiguous same-source/same-line run inside
        // each function. `find_line` already maps a pc to the nearest record at
        // or before it, line stepping compares (source, line) keys, and the
        // debugger arms a line breakpoint once per function; the later records
        // of one run are therefore redundant. A line that reappears in a later
        // run keeps that run's first address.
        std::stable_sort(kdbg.lines.begin(), kdbg.lines.end(),
                         [](const debug::KdbgLine& left,
                            const debug::KdbgLine& right) {
                             return left.address < right.address;
                         });
        std::vector<debug::KdbgLine> coalesced;
        coalesced.reserve(kdbg.lines.size());
        std::size_t current_function = static_cast<std::size_t>(-1);
        bool have_line = false;
        std::uint32_t last_source = 0;
        std::uint32_t last_line = 0;
        bool last_breakable = true;
        for (const debug::KdbgLine& line : kdbg.lines) {
            std::size_t containing = static_cast<std::size_t>(-1);
            std::uint64_t best_begin = 0;
            for (std::size_t index = 0; index < kdbg.functions.size(); ++index) {
                const debug::KdbgFunction& function = kdbg.functions[index];
                if (line.address >= function.start &&
                    line.address < function.end &&
                    (containing == static_cast<std::size_t>(-1) ||
                     function.start >= best_begin)) {
                    containing = index;
                    best_begin = function.start;
                }
            }
            if (containing == static_cast<std::size_t>(-1)) {
                continue;
            }
            if (containing != current_function) {
                current_function = containing;
                have_line = false;
            }
            if (have_line && line.source == last_source &&
                line.line == last_line && line.breakable == last_breakable) {
                continue;
            }
            coalesced.push_back(line);
            last_source = line.source;
            last_line = line.line;
            last_breakable = line.breakable;
            have_line = true;
        }
        kdbg.lines = std::move(coalesced);

        // A source with no surviving line record cannot resolve a line
        // breakpoint or label a stopped frame; keeping its path only bloats the
        // payload. Source ids stay sparse; KDBG ids are opaque keys.
        std::unordered_set<std::uint32_t> used_sources;
        for (const debug::KdbgLine& line : kdbg.lines) {
            used_sources.insert(line.source);
        }
        std::erase_if(kdbg.sources, [&](const debug::KdbgSource& source) {
            return used_sources.find(source.id) == used_sources.end();
        });

        // A type is retained when a retained function's return type, a retained
        // variable's type, or a retained global's type reaches it directly or
        // through an aggregate member, array element, pointer target or base.
        // Type names are the references, so the closure is name-based.
        std::unordered_set<std::string> needed_types;
        const auto add_type = [&](const std::string& name) {
            if (!name.empty() && name != "0") {
                needed_types.insert(name);
            }
        };
        for (const debug::KdbgFunction& function : kdbg.functions) {
            add_type(function.type);
        }
        for (const debug::KdbgVariable& variable : kdbg.variables) {
            add_type(variable.type);
        }
        for (const debug::KdbgVariable& variable : kdbg.indirect_variables) {
            add_type(variable.type);
        }
        for (const debug::KdbgSymbol& symbol : kdbg.symbols) {
            add_type(symbol.type);
        }
        std::unordered_map<std::string, const debug::KdbgType*> types_by_name;
        for (const debug::KdbgType& type : kdbg.types) {
            types_by_name.emplace(type.name, &type);
        }
        bool type_added = true;
        while (type_added) {
            type_added = false;
            std::vector<std::string> pending(needed_types.begin(),
                                             needed_types.end());
            for (const std::string& name : pending) {
                const auto found = types_by_name.find(name);
                if (found == types_by_name.end()) {
                    continue;
                }
                const debug::KdbgType& type = *found->second;
                const auto include = [&](const std::string& referenced) {
                    if (!referenced.empty() &&
                        needed_types.insert(referenced).second) {
                        type_added = true;
                    }
                };
                include(type.base);
                include(type.element);
                include(type.target);
                for (const debug::KdbgMember& member : type.members) {
                    include(member.type);
                }
            }
        }
        std::erase_if(kdbg.types, [&](const debug::KdbgType& type) {
            return needed_types.find(type.name) == needed_types.end();
        });
    }

    const auto bytes = debug::encode_kdbg(kdbg);
    LinkedSection section;
    section.name = ".kdbg";
    section.type = KroSectionType::Debug;
    section.flags = 0;
    section.address = 0;
    section.alignment = 1;
    section.data = bytes;
    section.size = bytes.size();

    // The debugger reports source paths from .debug_info, so that section has
    // to carry the same root-relative paths this function just wrote into
    // .kdbg. Its records are NUL-separated text; only the S records change.
    std::string rewritten;
    {
        const auto& text = debug_section->data;
        std::size_t start = 0;
        while (start < text.size()) {
            std::size_t end = start;
            while (end < text.size() && text[end] != 0) {
                ++end;
            }
            std::string record(
                reinterpret_cast<const char*>(text.data() + start), end - start);
            if (record.rfind("S ", 0) == 0) {
                const auto id_end = record.find(' ', 2);
                if (id_end != std::string::npos) {
                    std::uint32_t id = 0;
                    if (!parse_debug_id(std::string_view(record).substr(2, id_end - 2),
                                        id)) {
                        error = "malformed .debug_info record " +
                                quoted_record(record) +
                                ": the source id is not a number";
                        return false;
                    }
                    for (const auto& source : kdbg.sources) {
                        if (source.id == id) {
                            record = record.substr(0, id_end + 1) + source.path;
                            break;
                        }
                    }
                }
            }
            rewritten += record;
            rewritten.push_back('\0');
            start = end + 1;
        }
    }
    if (!rewritten.empty()) {
        debug_section->data.assign(rewritten.begin(), rewritten.end());
        // The rewrite shortens records when a source root is supplied; a section
        // table that kept the pre-rewrite size would name bytes the payload no
        // longer has, and the image writer lays the next section out from the
        // payload, not from this field. The KR32 writer records this size, so a
        // stale one leaks the original absolute path's byte count into the
        // image -- which made a root-remapped image differ between hosts that
        // opened the same sources under different absolute paths.
        debug_section->size = debug_section->data.size();
    }
    image.sections.push_back(std::move(section));
    return true;
}

bool write_kr32_executable(const LinkedImage& image, std::vector<std::uint8_t>& bytes,
                           std::string& error) {
    bytes.clear();
    std::vector<LinkedSymbol> symbols = image.symbols;
    std::sort(symbols.begin(), symbols.end(), [](const LinkedSymbol& left,
                                                 const LinkedSymbol& right) {
        const bool left_local = left.binding == KroSymbolBinding::Local;
        const bool right_local = right.binding == KroSymbolBinding::Local;
        if (left_local != right_local) {
            return !left_local;
        }
        if (left.name != right.name) {
            return left.name < right.name;
        }
        return left.value < right.value;
    });

    // Validate placement and every field the container narrows before building a
    // single table. The writer had no placement or overlap check and silently
    // truncated section/symbol sizes, alignments and section indices (DGX
    // Medium; Basalt Low).
    if (image.sections.size() > 0xFFFF) {
        error = "KR32 image has too many sections for its 16-bit symbol section index";
        return false;
    }
    if (image.entry > 0xFFFFFFFFu || image.base > 0xFFFFFFFFu) {
        error = "KR32 executable entry/base exceeds 32 bits";
        return false;
    }
    struct Kr32Span {
        std::uint64_t start;
        std::uint64_t end;
        std::string name;
    };
    std::vector<Kr32Span> spans;
    bool entry_is_executable = false;
    constexpr std::uint64_t kAddressLimit = 0x1'0000'0000ull;
    for (const auto& section : image.sections) {
        if (section.address > 0xFFFFFFFFu) {
            error = "KR32 section '" + section.name + "' address exceeds 32 bits";
            return false;
        }
        if (section.alignment > 0xFFFFFFFFu) {
            error = "KR32 section '" + section.name + "' alignment exceeds 32 bits";
            return false;
        }
        if (section.size > 0xFFFFFFFFu) {
            error = "KR32 section '" + section.name + "' size exceeds 32 bits";
            return false;
        }
        const bool nobits = section.type == KroSectionType::Bss;
        if (nobits && !section.data.empty()) {
            error = "KR32 bss section '" + section.name + "' carries payload bytes";
            return false;
        }
        if (!nobits && section.size != section.data.size()) {
            error = "KR32 section '" + section.name +
                    "' size does not match its payload";
            return false;
        }
        const std::uint64_t extent = nobits ? section.size : section.data.size();
        if ((section.flags & 0x1u) == 0) {
            continue;  // unallocated debug data is not part of the load image
        }
        const std::uint64_t start = section.address;
        if (start < image.base || extent > kAddressLimit - start) {
            error = "KR32 section '" + section.name +
                    "' is outside the image's address range";
            return false;
        }
        spans.push_back({start, start + extent, section.name});
        if ((section.flags & 0x4u) != 0 && image.entry >= start &&
            image.entry < start + extent) {
            entry_is_executable = true;
        }
    }
    if (!entry_is_executable) {
        error = "KR32 entry is outside every executable section";
        return false;
    }
    std::sort(spans.begin(), spans.end(), [](const Kr32Span& left, const Kr32Span& right) {
        return left.start < right.start;
    });
    for (std::size_t i = 1; i < spans.size(); ++i) {
        if (spans[i].start < spans[i - 1].end) {
            error = "KR32 allocated sections overlap: '" + spans[i - 1].name +
                    "' and '" + spans[i].name + "'";
            return false;
        }
    }
    for (const auto& symbol : symbols) {
        if (symbol.section != kUndefinedSection &&
            (symbol.section >= image.sections.size() || symbol.section >= 0xFFFFu)) {
            error = "KR32 symbol '" + symbol.name + "' has an out-of-range section";
            return false;
        }
        if (symbol.size > 0xFFFFFFFFu) {
            error = "KR32 symbol '" + symbol.name + "' size exceeds 32 bits";
            return false;
        }
    }

    std::vector<std::string> strings;
    std::unordered_map<std::string, std::uint32_t> string_offsets;
    std::size_t string_size = 1;
    const auto intern = [&](const std::string& name) {
        if (name.empty()) {
            return std::uint32_t{0};
        }
        const auto found = string_offsets.find(name);
        if (found != string_offsets.end()) {
            return found->second;
        }
        const auto offset = static_cast<std::uint32_t>(string_size);
        string_offsets.emplace(name, offset);
        strings.push_back(name);
        string_size += name.size() + 1;
        return offset;
    };
    for (const auto& section : image.sections) {
        static_cast<void>(intern(section.name));
    }
    for (const auto& symbol : symbols) {
        static_cast<void>(intern(symbol.name));
    }

    const auto section_table = kK32HeaderSize;
    const auto symbol_table = section_table + image.sections.size() * kK32SectionSize;
    const auto string_table = symbol_table + symbols.size() * kK32SymbolSize;
    std::uint64_t payload = align_up(string_table + string_size, 16);
    if (payload > std::numeric_limits<std::uint32_t>::max()) {
        error = "KR32 executable exceeds 32-bit addressing";
        return false;
    }
    bytes.assign(static_cast<std::size_t>(payload), 0);
    bytes[0] = 'K';
    bytes[1] = '3';
    bytes[2] = '2';
    bytes[3] = 0;
    write_u16(bytes, 4, 1);
    write_u16(bytes, 6, 1);
    write_u16(bytes, 8, static_cast<std::uint16_t>(kK32HeaderSize));
    write_u16(bytes, 10, 0);
    write_u32(bytes, 12, static_cast<std::uint32_t>(image.sections.size()));
    write_u32(bytes, 16, static_cast<std::uint32_t>(symbols.size()));
    write_u32(bytes, 20, 0);
    write_u32(bytes, 24, static_cast<std::uint32_t>(image.entry));
    write_u32(bytes, 28, static_cast<std::uint32_t>(image.base));
    write_u32(bytes, 32, static_cast<std::uint32_t>(string_table));
    write_u32(bytes, 36, static_cast<std::uint32_t>(string_size));

    for (std::size_t index = 0; index < image.sections.size(); ++index) {
        const auto& section = image.sections[index];
        const auto base = section_table + index * kK32SectionSize;
        write_u32(bytes, base + 0, intern(section.name));
        write_u16(bytes, base + 4, kr32_section_type(section.type));
        write_u16(bytes, base + 6, section.flags);
        if (section.address > std::numeric_limits<std::uint32_t>::max()) {
            error = "KR32 section address exceeds 32 bits";
            return false;
        }
        write_u32(bytes, base + 8, static_cast<std::uint32_t>(section.address));
        write_u32(bytes, base + 12, 0);
        write_u32(bytes, base + 16, static_cast<std::uint32_t>(section.size));
        write_u32(bytes, base + 20, static_cast<std::uint32_t>(section.alignment));
    }

    for (std::size_t index = 0; index < symbols.size(); ++index) {
        const auto& symbol = symbols[index];
        const auto base = symbol_table + index * kK32SymbolSize;
        write_u32(bytes, base + 0, intern(symbol.name));
        if (symbol.value > std::numeric_limits<std::uint32_t>::max()) {
            error = "KR32 symbol value exceeds 32 bits";
            return false;
        }
        write_u32(bytes, base + 4, static_cast<std::uint32_t>(symbol.value));
        write_u32(bytes, base + 8, static_cast<std::uint32_t>(symbol.size));
        write_u16(bytes, base + 12,
                  static_cast<std::uint16_t>(symbol.section == kUndefinedSection
                                                 ? 0xFFFF
                                                 : symbol.section));
        bytes[base + 14] = static_cast<std::uint8_t>(symbol.binding);
        bytes[base + 15] = 0;
    }

    bytes[static_cast<std::size_t>(string_table)] = 0;
    std::size_t cursor = 1;
    for (const auto& name : strings) {
        std::memcpy(bytes.data() + string_table + cursor, name.data(), name.size());
        cursor += name.size() + 1;
    }

    std::uint64_t payload_cursor = payload;
    for (std::size_t index = 0; index < image.sections.size(); ++index) {
        const auto& section = image.sections[index];
        const auto base = section_table + index * kK32SectionSize;
        if (section.data.empty()) {
            write_u32(bytes, base + 12, 0);
            continue;
        }
        payload_cursor = align_up(payload_cursor, std::max<std::uint64_t>(16, section.alignment));
        if (payload_cursor > 0xFFFFFFFFu ||
            section.data.size() > 0xFFFFFFFFu - payload_cursor) {
            error = "KR32 executable exceeds 32-bit file offsets";
            return false;
        }
        bytes.resize(static_cast<std::size_t>(payload_cursor + section.data.size()));
        std::memcpy(bytes.data() + payload_cursor, section.data.data(), section.data.size());
        write_u32(bytes, base + 12, static_cast<std::uint32_t>(payload_cursor));
        payload_cursor += section.data.size();
    }
    bytes.resize(static_cast<std::size_t>(payload_cursor));
    if (bytes.size() > std::numeric_limits<std::uint32_t>::max()) {
        error = "KR32 executable exceeds 32-bit file size";
        return false;
    }
    write_u32(bytes, 40, static_cast<std::uint32_t>(bytes.size()));
    write_u32(bytes, 44, 0);
    write_u32(bytes, 44, crc32(std::span<const std::uint8_t>(bytes).subspan(kK32HeaderSize)));
    return true;
}

}  // namespace krc::linker
