#include "test_framework.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <vector>

#include "json_lite.h"
#include "krc/debug/kdbg.h"
#include "krdbg/kdbg.h"

namespace {

std::uint32_t crc32(std::span<const std::uint8_t> data) {
    std::uint32_t crc = 0xFFFFFFFFU;
    for (const std::uint8_t byte : data) {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
        }
    }
    return ~crc;
}

// Recomputes the header CRC after a test mutates a header field. The CRC covers
// the whole payload with the CRC field itself zeroed.
void fix_header_crc(std::vector<std::uint8_t>& payload) {
    payload[52] = 0;
    payload[53] = 0;
    payload[54] = 0;
    payload[55] = 0;
    const std::uint32_t checksum = crc32(payload);
    payload[52] = static_cast<std::uint8_t>(checksum & 0xFFU);
    payload[53] = static_cast<std::uint8_t>((checksum >> 8) & 0xFFU);
    payload[54] = static_cast<std::uint8_t>((checksum >> 16) & 0xFFU);
    payload[55] = static_cast<std::uint8_t>((checksum >> 24) & 0xFFU);
}

std::uint32_t read_u32(const std::vector<std::uint8_t>& data, std::size_t offset) {
    return static_cast<std::uint32_t>(data[offset]) |
           (static_cast<std::uint32_t>(data[offset + 1]) << 8) |
           (static_cast<std::uint32_t>(data[offset + 2]) << 16) |
           (static_cast<std::uint32_t>(data[offset + 3]) << 24);
}

void write_u32(std::vector<std::uint8_t>& data, std::size_t offset,
               std::uint32_t value) {
    data[offset] = static_cast<std::uint8_t>(value & 0xFFU);
    data[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xFFU);
    data[offset + 2] = static_cast<std::uint8_t>((value >> 16) & 0xFFU);
    data[offset + 3] = static_cast<std::uint8_t>((value >> 24) & 0xFFU);
}

std::vector<std::uint8_t> read_binary(const std::string& name) {
    const std::filesystem::path path =
        std::filesystem::path(KRDBG_FIXTURE_DIR) / name;
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return {};
    }
    return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(input)),
                                     std::istreambuf_iterator<char>());
}

std::string read_text(const std::string& name) {
    const std::filesystem::path path =
        std::filesystem::path(KRDBG_FIXTURE_DIR) / name;
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return {};
    }
    return std::string((std::istreambuf_iterator<char>(input)),
                       std::istreambuf_iterator<char>());
}

std::string kind_name(krdbg::TypeKind kind) {
    switch (kind) {
    case krdbg::TypeKind::Builtin: return "builtin";
    case krdbg::TypeKind::Pointer: return "pointer";
    case krdbg::TypeKind::Array: return "array";
    case krdbg::TypeKind::Struct: return "struct";
    case krdbg::TypeKind::Union: return "union";
    case krdbg::TypeKind::Enum: return "enum";
    case krdbg::TypeKind::Function: return "function";
    case krdbg::TypeKind::Unknown: return "unknown";
    }
    return "unknown";
}

std::string type_name(const krdbg::DebugInfo& info, krdbg::TypeId id) {
    return id < info.types.size() ? info.types[id].name : std::string{};
}

const krdbg::VariableInfo* find_variable(const krdbg::DebugInfo& info,
                                         const std::string& name) {
    for (const krdbg::VariableInfo& variable : info.variables) {
        if (variable.name == name) {
            return &variable;
        }
    }
    return nullptr;
}

const krdbg::FunctionInfo* find_function_at(const krdbg::DebugInfo& info,
                                            std::uint64_t begin) {
    for (const krdbg::FunctionInfo& function : info.functions) {
        if (function.begin == begin) {
            return &function;
        }
    }
    return nullptr;
}

// Encodes a hand-built KdbgImage and translates it back, so a test can cover a
// record no compiler path emits yet without a committed fixture.
krdbg::DebugInfo translate_image(const krc::debug::KdbgImage& image) {
    const std::vector<std::uint8_t> payload = krc::debug::encode_kdbg(image);
    CHECK(!payload.empty());
    krdbg::DebugInfo info;
    std::string error;
    CHECK(krdbg::kdbg::read_payload(payload, info, error));
    CHECK(error.empty());
    return info;
}

} // namespace

KRDBG_TEST(kdbg_section_translates_the_k32_fixture) {
    const std::vector<std::uint8_t> container = read_binary("fake.kr32");
    CHECK(!container.empty());
    krdbg::DebugInfo info;
    std::string error;
    CHECK(krdbg::kdbg::read_section(container, info, error));
    CHECK(error.empty());

    CHECK_EQ(info.target_id, 1U);
    CHECK_EQ(info.abi_version, 1U);
    CHECK_EQ(info.compiler, "krc");
    CHECK_EQ(info.pointer_bits, 32U);

    CHECK_EQ(info.sources.size(), 1U);
    CHECK_EQ(info.sources[0].id, 0U);
    CHECK_EQ(info.sources[0].path, "tests/fixtures/kdbg/fake.c");
    CHECK_EQ(info.sources[0].name, "fake.c");

    CHECK_EQ(info.functions.size(), 2U);
    CHECK_EQ(info.functions[0].name, "util_add");
    CHECK_EQ(info.functions[0].begin, 0x10000U);
    CHECK_EQ(info.functions[1].name, "_start");
    CHECK_EQ(info.functions[1].begin, 0x1006CU);
    CHECK(info.lines.size() > 0U);

    CHECK_EQ(info.types.size(), 2U);
    CHECK_EQ(info.types[0].name, "i32");
    CHECK_EQ(info.types[1].name, "Point");
    CHECK_EQ(info.types[1].kind, krdbg::TypeKind::Struct);
    CHECK_EQ(info.types[1].size, 8U);
    CHECK_EQ(info.types[1].members.size(), 2U);

    const krdbg::VariableInfo* total = find_variable(info, "total");
    CHECK(total != nullptr);
    CHECK(total != nullptr && total->location.kind == krdbg::LocationKind::FrameOffset);
    CHECK(total != nullptr && total->location.frame_offset == 8);
    CHECK(total != nullptr && total->size == 4U);
    CHECK(total != nullptr && type_name(info, total->type) == "i32");
    const krdbg::VariableInfo* point = find_variable(info, "p");
    CHECK(point != nullptr);
    CHECK(point != nullptr && point->location.frame_offset == 20);
    CHECK(point != nullptr && type_name(info, point->type) == "Point");
}

KRDBG_TEST(kdbg_payload_and_section_translate_identically) {
    const std::vector<std::uint8_t> payload = read_binary("fake.kdbg");
    const std::vector<std::uint8_t> container = read_binary("fake.kr32");
    CHECK(!payload.empty());
    CHECK(!container.empty());

    krdbg::DebugInfo from_payload;
    krdbg::DebugInfo from_section;
    std::string error;
    CHECK(krdbg::kdbg::read_payload(payload, from_payload, error));
    CHECK(krdbg::kdbg::read_section(container, from_section, error));

    CHECK_EQ(from_payload.target_id, from_section.target_id);
    CHECK_EQ(from_payload.functions.size(), from_section.functions.size());
    CHECK_EQ(from_payload.variables.size(), from_section.variables.size());
    CHECK_EQ(from_payload.types.size(), from_section.types.size());
    CHECK_EQ(from_payload.sources.size(), from_section.sources.size());
    CHECK_EQ(from_payload.sources[0].path, from_section.sources[0].path);
}

KRDBG_TEST(kdbg_translation_matches_krc_json_for_every_carried_field) {
    const std::vector<std::uint8_t> container = read_binary("fake.kr32");
    krdbg::DebugInfo info;
    std::string error;
    CHECK(krdbg::kdbg::read_section(container, info, error));

    test_json::Value expected;
    const std::string json = read_text("fake.krc.json");
    CHECK(!json.empty());
    std::string json_error;
    const bool parsed = test_json::parse(json, expected, json_error);
    CHECK(parsed);
    if (!parsed) {
        return;
    }

    CHECK_EQ(expected["target"].number, static_cast<long long>(info.target_id));
    CHECK_EQ(expected["abi"].number, static_cast<long long>(info.abi_version));
    CHECK_EQ(expected["minor"].number, 1);
    CHECK_EQ(expected["pointer"].number,
             static_cast<long long>(info.pointer_bits / 8U));
    CHECK_EQ(expected["compiler"].text, info.compiler);

    const auto& sources = expected["sources"].array;
    CHECK_EQ(sources.size(), info.sources.size());
    for (std::size_t index = 0; index < sources.size() && index < info.sources.size();
         ++index) {
        CHECK_EQ(sources[index]["id"].number,
                 static_cast<long long>(info.sources[index].id));
        CHECK_EQ(sources[index]["path"].text, info.sources[index].path);
    }

    const auto& functions = expected["functions"].array;
    CHECK_EQ(functions.size(), info.functions.size());
    for (std::size_t index = 0; index < functions.size() &&
                                index < info.functions.size();
         ++index) {
        CHECK_EQ(functions[index]["name"].text, info.functions[index].name);
        CHECK_EQ(functions[index]["start"].number,
                 static_cast<long long>(info.functions[index].begin));
        CHECK_EQ(functions[index]["end"].number,
                 static_cast<long long>(info.functions[index].end));
    }

    const auto& variables = expected["variables"].array;
    // Locals come first; data symbols are appended as absolute globals and are
    // not part of krc's `variables` dump.
    CHECK(info.variables.size() >= variables.size());
    for (std::size_t index = 0; index < variables.size() &&
                                index < info.variables.size();
         ++index) {
        const krdbg::VariableInfo& variable = info.variables[index];
        const test_json::Value& want = variables[index];
        CHECK_EQ(want["function"].text, variable.function);
        CHECK_EQ(want["name"].text, variable.name);
        CHECK_EQ(want["offset"].number, variable.location.frame_offset);
        CHECK_EQ(want["size"].number, static_cast<long long>(variable.size));
        CHECK_EQ(want["type"].text, type_name(info, variable.type));
    }

    // KDBG v1.1 carries parameter/local/static metadata and the owning scope.
    const auto& variable_info = expected["variableInfo"].array;
    for (const test_json::Value& want : variable_info) {
        const auto found = std::find_if(
            info.variables.begin(), info.variables.end(),
            [&want](const krdbg::VariableInfo& variable) {
                return variable.function == want["function"].text &&
                       variable.name == want["name"].text;
            });
        CHECK(found != info.variables.end());
        if (found == info.variables.end()) {
            continue;
        }
        CHECK_EQ(want["scope"].text, found->scope);
        if (want["kind"].text == "param") {
            CHECK((found->flags & krdbg::VariableParam) != 0U);
        } else if (want["kind"].text == "local") {
            CHECK((found->flags & krdbg::VariableLocal) != 0U);
        } else if (want["kind"].text == "static") {
            CHECK((found->flags & krdbg::VariableStatic) != 0U);
        }
    }

    const auto& types = expected["types"].array;
    CHECK_EQ(types.size(), info.types.size());
    for (std::size_t index = 0; index < types.size() && index < info.types.size();
         ++index) {
        const krdbg::TypeInfo& type = info.types[index];
        const test_json::Value& want = types[index];
        CHECK_EQ(want["name"].text, type.name);
        CHECK_EQ(want["size"].number, static_cast<long long>(type.size));
        CHECK_EQ(want["kind"].text, kind_name(type.kind));
        CHECK_EQ(want["members"].array.size(), type.members.size());
        for (std::size_t member = 0;
             member < want["members"].array.size() && member < type.members.size();
             ++member) {
            CHECK_EQ(want["members"].array[member]["name"].text,
                     type.members[member].name);
            CHECK_EQ(want["members"].array[member]["offset"].number,
                     static_cast<long long>(type.members[member].offset));
            CHECK_EQ(want["members"].array[member]["type"].text,
                     type_name(info, type.members[member].type));
        }
    }
}

KRDBG_TEST(kdbg_rejects_truncated_bad_crc_and_bad_version) {
    const std::vector<std::uint8_t> payload = read_binary("fake.kdbg");
    CHECK(payload.size() > 128U);
    krdbg::DebugInfo info;
    std::string error;

    const std::span<const std::uint8_t> shorter(payload.data(),
                                                std::min<std::size_t>(32, payload.size()));
    CHECK(!krdbg::kdbg::read_payload(shorter, info, error));
    CHECK(error.find("shorter") != std::string::npos);

    std::vector<std::uint8_t> bad_magic = payload;
    bad_magic[0] = 'X';
    CHECK(!krdbg::kdbg::read_payload(bad_magic, info, error));
    CHECK(error.find("magic") != std::string::npos);

    std::vector<std::uint8_t> bad_version = payload;
    bad_version[4] = 2;
    bad_version[5] = 0;
    CHECK(!krdbg::kdbg::read_payload(bad_version, info, error));
    CHECK(error.find("version") != std::string::npos);

    std::vector<std::uint8_t> bad_crc = payload;
    bad_crc[100] ^= 0xFFU;
    CHECK(!krdbg::kdbg::read_payload(bad_crc, info, error));
    CHECK(error.find("checksum") != std::string::npos);
}

KRDBG_TEST(kdbg_rejects_a_bad_section_table_and_a_missing_section) {
    const std::vector<std::uint8_t> payload = read_binary("fake.kdbg");
    krdbg::DebugInfo info;
    std::string error;

    std::vector<std::uint8_t> bad_table = payload;
    bad_table[40] = 0xFF;
    bad_table[41] = 0xFF;
    bad_table[42] = 0xFF;
    bad_table[43] = 0xFF;
    fix_header_crc(bad_table);
    CHECK(!krdbg::kdbg::read_payload(bad_table, info, error));
    CHECK(error.find("section table") != std::string::npos);

    // A record length beyond its section is the "bad record length" case. Both
    // the section CRC and the header CRC must be valid for the record parser to
    // be reached.
    std::vector<std::uint8_t> bad_record = payload;
    const std::uint32_t table = read_u32(bad_record, 40);
    const std::uint32_t section_offset = read_u32(bad_record, table + 8);
    const std::uint32_t section_size = read_u32(bad_record, table + 12);
    CHECK(section_size > 8U);
    write_u32(bad_record, section_offset + 4, 0xFFFFFFFFU);
    write_u32(bad_record, table + 16,
              crc32(std::span<const std::uint8_t>(bad_record).subspan(section_offset,
                                                                      section_size)));
    fix_header_crc(bad_record);
    CHECK(!krdbg::kdbg::read_payload(bad_record, info, error));
    CHECK(error.find("record") != std::string::npos);

    const std::vector<std::uint8_t> zeros(64, 0);
    CHECK(!krdbg::kdbg::read_section(zeros, info, error));
    CHECK(!error.empty());

    // Rename the container section so find_kdbg_section cannot find it.
    std::vector<std::uint8_t> renamed = read_binary("fake.kr32");
    const std::array<std::uint8_t, 6> name{'.', 'k', 'd', 'b', 'g', '\0'};
    const auto found = std::search(renamed.begin(), renamed.end(), name.begin(), name.end());
    CHECK(found != renamed.end());
    if (found != renamed.end()) {
        *found = '.';
        *(found + 1) = 'x';
        CHECK(!krdbg::kdbg::read_section(renamed, info, error));
        CHECK(error.find("not found") != std::string::npos);
    }
}

KRDBG_TEST(kdbg_translates_location_records) {
    krc::debug::KdbgImage image;
    image.target_id = 5;
    image.pointer_width = 4;
    image.functions = {{"main", 0x1000, 0x1040, 0, ""}};
    image.variables = {
        {"main", "x", 4, 4, "int"},
        {"main", "f", 8, 4, "float"},
    };
    image.variable_info = {
        {"main", "x", krc::debug::KdbgVariableKind::Local, 0, "main"},
        {"main", "f", krc::debug::KdbgVariableKind::Local, 0, "main"},
    };
    // Deliberately unsorted: the translator must order by (function, name,
    // start) so location selection is deterministic.
    image.locations = {
        {"main", "x", 10, false, 0x1020, 0x1030},
        {"main", "f", 2, true, 0x1010, 0x1020},
        {"main", "x", 9, false, 0x1000, 0x1018},
    };

    const krdbg::DebugInfo info = translate_image(image);
    CHECK_EQ(info.locations.size(), 3U);
    // The fp flag selects the floating-point register file; "f" sorts before
    // "x".
    CHECK_EQ(info.locations[0].function, "main");
    CHECK_EQ(info.locations[0].name, "f");
    CHECK_EQ(info.locations[0].location.group, "fpr");
    CHECK_EQ(info.locations[0].location.index, 2);
    CHECK_EQ(info.locations[0].start, 0x1010U);
    CHECK_EQ(info.locations[0].end, 0x1020U);
    CHECK_EQ(info.locations[1].name, "x");
    CHECK_EQ(info.locations[1].start, 0x1000U);
    CHECK_EQ(info.locations[1].end, 0x1018U);
    CHECK_EQ(info.locations[1].location.kind, krdbg::LocationKind::Register);
    CHECK_EQ(info.locations[1].location.group, "gpr");
    CHECK_EQ(info.locations[1].location.index, 9);
    CHECK_EQ(info.locations[2].name, "x");
    CHECK_EQ(info.locations[2].start, 0x1020U);
    CHECK_EQ(info.locations[2].location.index, 10);

    // A payload with no Location records leaves the vector empty; the v1
    // fixtures are covered byte-for-byte by the parity tests above.
    krc::debug::KdbgImage without_locations = image;
    without_locations.locations.clear();
    CHECK(translate_image(without_locations).locations.empty());
}

KRDBG_TEST(kdbg_translates_indirect_variables) {
    krc::debug::KdbgImage image;
    image.target_id = 5;
    image.pointer_width = 4;
    image.functions = {{"sum_vec", 0x1000, 0x1040, 0, ""}};
    image.types = {{"i32", 4, "builtin", "", "", 0, "", {}},
                   {"Vec", 8, "struct", "", "", 0, "",
                    {{"x", 0, 4, "i32"}, {"y", 4, 4, "i32"}}}};
    // A by-value record parameter: the offset names the argument slot holding its
    // address, and type/size describe the object there (v1.2, ADR 0067).
    image.indirect_variables = {{"sum_vec", "v", 0xFFFFFFF8U, 8, "Vec"}};
    image.variable_info = {
        {"sum_vec", "v", krc::debug::KdbgVariableKind::Parameter, 0, "sum_vec"}};

    const std::vector<std::uint8_t> payload = krc::debug::encode_kdbg(image);
    CHECK(payload.size() > 8U);
    // A payload carrying the record declares minor 2 even though the caller left
    // the image's minor at its default of 1.
    CHECK_EQ(payload[6], 2U);
    CHECK_EQ(payload[7], 0U);

    const krdbg::DebugInfo info = translate_image(image);
    CHECK_EQ(info.variables.size(), 1U);
    const krdbg::VariableInfo* vec = find_variable(info, "v");
    CHECK(vec != nullptr);
    if (vec == nullptr) {
        return;
    }
    CHECK(vec->location.kind == krdbg::LocationKind::IndirectFrameOffset);
    CHECK_EQ(vec->location.frame_offset, std::int64_t{-8});
    CHECK_EQ(vec->size, 8U);
    CHECK_EQ(type_name(info, vec->type), "Vec");
    CHECK((vec->flags & krdbg::VariableParam) != 0U);
    CHECK_EQ(vec->scope, "sum_vec");
}

KRDBG_TEST(kdbg_reads_a_v1_1_payload_without_indirect_records) {
    const std::vector<std::uint8_t> payload = read_binary("fake.kdbg");
    CHECK(!payload.empty());

    krc::debug::KdbgImage raw;
    std::string error;
    CHECK(krc::debug::decode_kdbg(payload, raw, error));
    CHECK_EQ(raw.minor_version, 1U);
    CHECK(raw.indirect_variables.empty());
    // A requirement on a v1.2-only record reports an old payload, not a payload
    // from a newer reader; the reader still decodes every v1.1 record.
    std::string requirement;
    CHECK(!krc::debug::require_kdbg_feature(
        raw, krc::debug::KdbgFeature::IndirectVariables, requirement));
    CHECK(requirement.find("predates the indirect-variable") !=
          std::string::npos);

    // The consumer translation is unchanged: the direct variables are still
    // listed with their frame offsets.
    krdbg::DebugInfo info;
    CHECK(krdbg::kdbg::read_payload(payload, info, error));
    const krdbg::VariableInfo* total = find_variable(info, "total");
    CHECK(total != nullptr);
    CHECK(total != nullptr &&
          total->location.kind == krdbg::LocationKind::FrameOffset);
    CHECK(total != nullptr && total->location.frame_offset == 8);

    // A v1 payload (minor 0) still decodes: the reader accepts every older minor
    // and only reports the missing records when a caller requires one.
    std::vector<std::uint8_t> v1 = payload;
    v1[6] = 0;
    v1[7] = 0;
    fix_header_crc(v1);
    krc::debug::KdbgImage v1_image;
    CHECK(krc::debug::decode_kdbg(v1, v1_image, error));
    CHECK_EQ(v1_image.minor_version, 0U);
    CHECK(v1_image.indirect_variables.empty());
}

KRDBG_TEST(kdbg_derives_the_function_symbol_from_the_scope_record) {
    krc::debug::KdbgImage image;
    image.target_id = 5;
    image.pointer_width = 4;
    // A KR32/KR16-style producer: F carries the display name, V/W and the
    // function-scope K record carry the mangled symbol.
    image.functions = {
        {"Counter::add", 0x1000, 0x1020, 0, ""},
        // A kr216-style producer: V/W carry the display name, and the K symbol
        // differs, so the display name stays the variable identity.
        {"Widget::draw", 0x2000, 0x2020, 0, ""},
        // No K record at all: the F name is the identity.
        {"plain", 0x3000, 0x3020, 0, ""},
    };
    image.variables = {
        {"Counter_add", "by", 4, 4, "int"},
        {"Widget::draw", "this", 4, 4, "Widget*"},
        {"plain", "x", 4, 4, "int"},
    };
    image.variable_info = {
        {"Counter_add", "by", krc::debug::KdbgVariableKind::Parameter, 0,
         "Counter_add"},
        {"Widget::draw", "this", krc::debug::KdbgVariableKind::Parameter, 0,
         "Widget::draw"},
        {"plain", "x", krc::debug::KdbgVariableKind::Local, 0, "plain"},
    };
    image.scopes = {
        {"Counter_add", "Counter_add", "", 0x1000, 0x1020},
        {"Widget_draw", "Widget_draw", "", 0x2000, 0x2020},
    };

    const krdbg::DebugInfo info = translate_image(image);
    const krdbg::FunctionInfo* counter = find_function_at(info, 0x1000);
    CHECK(counter != nullptr);
    CHECK(counter != nullptr && counter->name == "Counter::add");
    CHECK(counter != nullptr && counter->symbol == "Counter_add");
    CHECK(counter != nullptr && counter->identity() == "Counter_add");

    const krdbg::FunctionInfo* widget = find_function_at(info, 0x2000);
    CHECK(widget != nullptr);
    CHECK(widget != nullptr && widget->name == "Widget::draw");
    CHECK(widget != nullptr && widget->symbol == "Widget::draw");
    CHECK(widget != nullptr && widget->identity() == "Widget::draw");

    const krdbg::FunctionInfo* plain = find_function_at(info, 0x3000);
    CHECK(plain != nullptr);
    CHECK(plain != nullptr && plain->name == "plain");
    CHECK(plain != nullptr && plain->symbol == "plain");
}
