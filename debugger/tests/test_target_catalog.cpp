#include "test_framework.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#include "krdbg/project.h"
#include "krdbg/target_catalog.h"

namespace tc = krdbg;
namespace pm = krdbg::project;

namespace {

std::filesystem::path test_work_root() {
#if defined(KRDBG_TEST_TEMP_DIR)
    return std::filesystem::path(KRDBG_TEST_TEMP_DIR);
#else
    return std::filesystem::temp_directory_path();
#endif
}

std::filesystem::path repo_root() {
#if defined(KRDBG_SOURCE_ROOT)
    return std::filesystem::path(KRDBG_SOURCE_ROOT).parent_path();
#else
    return std::filesystem::current_path();
#endif
}

tc::TargetCatalogLoadResult load_shipped(std::string_view target) {
    return tc::load_target_catalog(
        (repo_root() / "krc" / "targets" / std::string(target)).generic_string());
}

struct TempDir {
    std::filesystem::path path;

    TempDir() {
        static unsigned counter = 0;
        const auto stamp =
            std::chrono::steady_clock::now().time_since_epoch().count();
        path = test_work_root() /
               ("krdbg-catalog-" + std::to_string(stamp) + "-" +
                std::to_string(counter++));
        std::error_code code;
        std::filesystem::create_directories(path, code);
        CHECK(!code);
    }
    ~TempDir() {
        std::error_code code;
        std::filesystem::remove_all(path, code);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    [[nodiscard]] std::string text() const { return path.generic_string(); }
    void write(std::string_view relative, std::string_view content) const {
        const std::filesystem::path file =
            path / std::filesystem::path(std::string(relative));
        std::error_code code;
        std::filesystem::create_directories(file.parent_path(), code);
        std::ofstream output(file, std::ios::binary);
        output.write(content.data(), static_cast<std::streamsize>(content.size()));
    }
};

constexpr std::string_view kDefaultRegions = R"json([
      { "id": "kernel", "label": "Kernel RAM", "start": "0x00000000", "size": "0x08000000", "kind": "kernel" },
      { "id": "user", "label": "User RAM", "start": "0x08000000", "size": "0x08000000", "kind": "user" }
    ])json";

constexpr std::string_view kDefaultExamples = R"json([
      { "label": "Hello", "path": "examples/hello.c", "description": "fixture example" }
    ])json";

constexpr std::string_view kDefaultGroups = R"json([
    {
      "id": "runtime", "label": "Runtime", "section": "libraries",
      "selection": "one", "required": true,
      "items": [
        { "id": "standard", "label": "Standard", "description": "default runtime",
          "default": true, "fallback": "full",
          "units": [ { "path": "runtime/std.c", "kind": "source" } ] },
        { "id": "full", "label": "Full", "description": "wide runtime", "far_calls": true,
          "units": [ { "path": "runtime/full.s", "kind": "source" } ] }
      ]
    },
    {
      "id": "libraries", "label": "Optional libraries", "section": "libraries",
      "selection": "many",
      "items": [
        { "id": "x", "label": "X", "description": "x library", "default": true,
          "units": [ { "path": "extras/x.c", "kind": "source" } ] },
        { "id": "y", "label": "Y", "description": "y library",
          "units": [ { "path": "extras/y.c", "kind": "source" } ] }
      ]
    },
    {
      "id": "kernel", "label": "Kernel", "section": "boot",
      "selection": "one", "required": false, "allow_none": true,
      "items": [
        { "id": "minimal", "label": "Minimal", "description": "small kernel",
          "entry": "_start",
          "units": [ { "path": "kernel/k.s", "kind": "source" } ] }
      ]
    }
  ])json";

struct Fixture {
    TempDir temp;

    Fixture() {
        temp.write("runtime/std.c", "int runtime_standard;\n");
        temp.write("runtime/full.c", "int runtime_full;\n");
        temp.write("runtime/full.s", "; full runtime\n");
        temp.write("extras/x.c", "int extras_x;\n");
        temp.write("extras/y.c", "int extras_y;\n");
        temp.write("kernel/k.s", "; kernel\n");
        temp.write("examples/hello.c", "int main(void) { return 0; }\n");
    }

    [[nodiscard]] std::string catalog_json(
        std::string_view groups = kDefaultGroups,
        std::string_view regions = kDefaultRegions,
        std::string_view examples = kDefaultExamples,
        std::string_view levels = R"json(["-O0", "-O1", "-O2", "-Os"])json",
        std::string_view default_level = "-O2",
        bool supports_listings = true) const {
        std::string json;
        json += "{\n";
        json += "  \"format\": \"krdbg-target-catalog\",\n";
        json += "  \"version\": 1,\n";
        json += "  \"target\": \"kr232\",\n";
        json += "  \"display_name\": \"KR232\",\n";
        json += "  \"project_extension\": \".kr232proj\",\n";
        json += "  \"optimization_levels\": " + std::string(levels) + ",\n";
        json += "  \"default_optimization\": \"" + std::string(default_level) + "\",\n";
        json += std::string("  \"supports_listings\": ") +
                (supports_listings ? "true" : "false") + ",\n";
        json += "  \"source_extensions\": [\".c\", \".cpp\", \".s\"],\n";
        json += "  \"memory\": { \"regions\": " + std::string(regions) + " },\n";
        json += "  \"groups\": " + std::string(groups) + ",\n";
        json += "  \"examples\": " + std::string(examples) + "\n";
        json += "}\n";
        return json;
    }

    [[nodiscard]] std::string write_catalog(std::string_view json) const {
        temp.write("catalog.json", json);
        return (temp.path / "catalog.json").generic_string();
    }

    tc::TargetCatalogLoadResult load(std::string_view groups = kDefaultGroups,
                                     std::string_view regions = kDefaultRegions,
                                     std::string_view examples = kDefaultExamples,
                                     bool supports_listings = true) {
        const std::string file = write_catalog(
            catalog_json(groups, regions, examples,
                         R"json(["-O0", "-O1", "-O2", "-Os"])json", "-O2",
                         supports_listings));
        return tc::load_target_catalog(file);
    }
};

} // namespace

// ---------------------------------------------------------------------------
// Shipped catalogs
// ---------------------------------------------------------------------------

KRDBG_TEST(target_catalog_loads_each_shipped_catalog) {
    for (const std::string& target : pm::target_ids()) {
        const tc::TargetCatalogLoadResult loaded = load_shipped(target);
        CHECK(loaded.ok);
        CHECK_EQ(loaded.diagnostics.error_count(), static_cast<std::size_t>(0));
        CHECK(loaded.diagnostics.empty());
        CHECK_EQ(loaded.catalog.target, target);
        CHECK_EQ(loaded.catalog.project_extension,
                 std::string(pm::project_extension_for(target)));
        CHECK(!loaded.catalog.display_name.empty());
        CHECK(!loaded.catalog.directory.empty());
        CHECK(!loaded.catalog.file.empty());
        CHECK_EQ(loaded.catalog.default_optimization, std::string("-O2"));
        CHECK(loaded.catalog.optimization_levels ==
              std::vector<std::string>({"-O0", "-O1", "-O2", "-Os"}));
        CHECK(loaded.catalog.supports_listings);
        CHECK(loaded.catalog.source_extensions ==
              std::vector<std::string>({".c", ".cc", ".cpp", ".cxx", ".s"}));
        CHECK(!loaded.catalog.groups.empty());
        CHECK(!loaded.catalog.examples.empty());
        CHECK(!loaded.catalog.memory_regions.empty());
        for (const tc::TargetCatalogExample& example : loaded.catalog.examples) {
            CHECK(!example.label.empty());
            CHECK(!example.path.empty());
            CHECK(std::filesystem::is_regular_file(
                loaded.catalog.asset_path(example.path)));
        }
        CHECK(loaded.catalog.find_group("runtime") != nullptr);
    }
}

KRDBG_TEST(target_catalog_kr232_mirrors_runtime_kernel_and_regions) {
    const tc::TargetCatalogLoadResult loaded = load_shipped("kr232");
    CHECK(loaded.ok);
    const tc::TargetCatalog& catalog = loaded.catalog;

    CHECK(catalog.has_group("runtime"));
    CHECK(catalog.has_group("libraries"));
    CHECK(catalog.has_group("kernel"));
    CHECK(catalog.has_boot_groups());

    const tc::TargetCatalogGroup* runtime = catalog.find_group("runtime");
    CHECK(runtime != nullptr);
    if (runtime != nullptr) {
        CHECK(runtime->selection == tc::TargetCatalogSelection::One);
        CHECK(runtime->required);
        CHECK_EQ(runtime->items.size(), static_cast<std::size_t>(3));
        const tc::TargetCatalogItem* standard = runtime->default_item();
        CHECK(standard != nullptr);
        if (standard != nullptr) {
            CHECK_EQ(standard->id, std::string("standard"));
            CHECK_EQ(standard->fallback, std::string("full"));
            CHECK(!standard->far_calls);
            CHECK_EQ(standard->units.size(), static_cast<std::size_t>(1));
            if (!standard->units.empty()) {
                CHECK_EQ(standard->units.front().path, std::string("runtime/crt0.s"));
                CHECK(std::filesystem::is_regular_file(
                    catalog.asset_path(standard->units.front().path)));
            }
        }
        const tc::TargetCatalogItem* full = runtime->find_item("full");
        CHECK(full != nullptr);
        if (full != nullptr) {
            CHECK(full->far_calls);
            CHECK_EQ(full->units.size(), static_cast<std::size_t>(4));
            CHECK_EQ(full->units.at(0).path, std::string("runtime/crt0.s"));
            CHECK_EQ(full->units.at(1).path, std::string("runtime/libc_full.c"));
            CHECK_EQ(full->units.at(2).path, std::string("runtime/fileio_full.s"));
            CHECK_EQ(full->units.at(3).path, std::string("runtime/eh.s"));
            for (const tc::TargetCatalogUnit& unit : full->units) {
                CHECK(std::filesystem::is_regular_file(
                    catalog.asset_path(unit.path)));
            }
        }
        const tc::TargetCatalogItem* user = runtime->find_item("user");
        CHECK(user != nullptr);
        if (user != nullptr) {
            CHECK(!user->far_calls);
            CHECK_EQ(user->units.size(), static_cast<std::size_t>(3));
            CHECK_EQ(user->units.at(0).path,
                     std::string("runtime/crt0_user.s"));
            CHECK_EQ(user->units.at(1).path,
                     std::string("runtime/libc_user.c"));
            CHECK_EQ(user->units.at(2).path,
                     std::string("runtime/syscall.s"));
            for (const tc::TargetCatalogUnit& unit : user->units) {
                CHECK(std::filesystem::is_regular_file(
                    catalog.asset_path(unit.path)));
            }
        }
    }

    const tc::TargetCatalogGroup* libraries = catalog.find_group("libraries");
    CHECK(libraries != nullptr);
    if (libraries != nullptr) {
        CHECK(libraries->selection == tc::TargetCatalogSelection::Many);
        CHECK(!libraries->required);
        CHECK_EQ(libraries->items.size(), static_cast<std::size_t>(6));
        CHECK_EQ(libraries->default_items().size(),
                 static_cast<std::size_t>(6));
        for (const tc::TargetCatalogItem& item : libraries->items) {
            CHECK(item.is_default);
            CHECK(!item.units.empty());
            for (const tc::TargetCatalogUnit& unit : item.units) {
                CHECK(std::filesystem::is_regular_file(
                    catalog.asset_path(unit.path)));
            }
        }
        CHECK(libraries->find_item("display") != nullptr);
        CHECK(libraries->find_item("input") != nullptr);
    }

    const tc::TargetCatalogGroup* kernel = catalog.find_group("kernel");
    CHECK(kernel != nullptr);
    if (kernel != nullptr) {
        CHECK(kernel->selection == tc::TargetCatalogSelection::One);
        CHECK(!kernel->required);
        CHECK(kernel->allow_none);
        CHECK(kernel->default_item() == nullptr);
        CHECK_EQ(kernel->items.size(), static_cast<std::size_t>(1));
        const tc::TargetCatalogItem* minimal = kernel->find_item("minimal");
        CHECK(minimal != nullptr);
        if (minimal != nullptr) {
            CHECK_EQ(minimal->entry, std::string("_start"));
            CHECK_EQ(minimal->units.size(), static_cast<std::size_t>(1));
            if (!minimal->units.empty()) {
                CHECK_EQ(minimal->units.front().path,
                         std::string("kernel/kernel.s"));
                CHECK(std::filesystem::is_regular_file(
                    catalog.asset_path(minimal->units.front().path)));
            }
        }
    }

    const auto region = [&catalog](std::string_view id) -> const tc::TargetMemoryRegion* {
        for (const tc::TargetMemoryRegion& candidate : catalog.memory_regions) {
            if (candidate.id == id) {
                return &candidate;
            }
        }
        return nullptr;
    };
    const tc::TargetMemoryRegion* kernel_ram = region("kernel");
    const tc::TargetMemoryRegion* user_ram = region("user");
    const tc::TargetMemoryRegion* framebuffer = region("framebuffer");
    const tc::TargetMemoryRegion* device = region("device");
    CHECK(kernel_ram != nullptr);
    CHECK(user_ram != nullptr);
    CHECK(framebuffer != nullptr);
    CHECK(device != nullptr);
    if (kernel_ram != nullptr) {
        CHECK_EQ(kernel_ram->start, static_cast<std::uint64_t>(0x00000000));
        CHECK_EQ(kernel_ram->size, static_cast<std::uint64_t>(0x08000000));
        CHECK(kernel_ram->kind == tc::TargetMemoryRegionKind::Kernel);
    }
    if (user_ram != nullptr) {
        CHECK_EQ(user_ram->start, static_cast<std::uint64_t>(0x08000000));
        CHECK_EQ(user_ram->size, static_cast<std::uint64_t>(0x08000000));
        CHECK(user_ram->kind == tc::TargetMemoryRegionKind::User);
    }
    if (framebuffer != nullptr) {
        CHECK_EQ(framebuffer->start, static_cast<std::uint64_t>(0xFC000000));
        CHECK_EQ(framebuffer->size, static_cast<std::uint64_t>(0x02000000));
        CHECK(framebuffer->kind == tc::TargetMemoryRegionKind::Framebuffer);
    }
    if (device != nullptr) {
        CHECK_EQ(device->start, static_cast<std::uint64_t>(0xFFF00000));
        CHECK_EQ(device->size, static_cast<std::uint64_t>(0x000F0000));
        CHECK(device->kind == tc::TargetMemoryRegionKind::Device);
    }
}

KRDBG_TEST(target_catalog_kr32_and_kr216_carry_their_runtime_and_memory) {
    const tc::TargetCatalogLoadResult kr32 = load_shipped("kr32");
    CHECK(kr32.ok);
    CHECK(!kr32.catalog.has_boot_groups());
    CHECK(kr32.catalog.find_group("runtime") != nullptr);
    CHECK(kr32.catalog.find_group("kernel") == nullptr);
    if (!kr32.catalog.memory_regions.empty()) {
        const tc::TargetMemoryRegion& ram = kr32.catalog.memory_regions.front();
        CHECK_EQ(ram.id, std::string("ram"));
        CHECK_EQ(ram.start, static_cast<std::uint64_t>(0x00010000));
        CHECK_EQ(ram.size, static_cast<std::uint64_t>(0x08000000));
        CHECK(ram.kind == tc::TargetMemoryRegionKind::Ram);
    }
    const tc::TargetCatalogGroup* kr32_runtime = kr32.catalog.find_group("runtime");
    CHECK(kr32_runtime != nullptr);
    if (kr32_runtime != nullptr && kr32_runtime->default_item() != nullptr) {
        const tc::TargetCatalogItem* standard = kr32_runtime->default_item();
        CHECK_EQ(standard->units.size(), static_cast<std::size_t>(6));
        for (const tc::TargetCatalogUnit& unit : standard->units) {
            CHECK(unit.kind == tc::TargetCatalogUnitKind::Source);
            CHECK(std::filesystem::is_regular_file(
                kr32.catalog.asset_path(unit.path)));
        }
    }

    const tc::TargetCatalogLoadResult kr216 = load_shipped("kr216");
    CHECK(kr216.ok);
    CHECK(!kr216.catalog.has_boot_groups());
    CHECK(kr216.catalog.find_group("runtime") != nullptr);
    CHECK(kr216.catalog.find_group("kernel") == nullptr);
    if (kr216.catalog.memory_regions.size() >= 2) {
        CHECK_EQ(kr216.catalog.memory_regions.at(0).start,
                 static_cast<std::uint64_t>(0x0000));
        CHECK_EQ(kr216.catalog.memory_regions.at(0).size,
                 static_cast<std::uint64_t>(0xFF00));
        CHECK_EQ(kr216.catalog.memory_regions.at(1).start,
                 static_cast<std::uint64_t>(0xFF00));
        CHECK_EQ(kr216.catalog.memory_regions.at(1).size,
                 static_cast<std::uint64_t>(0x80));
        CHECK(kr216.catalog.memory_regions.at(1).kind ==
              tc::TargetMemoryRegionKind::Device);
    }
    const tc::TargetCatalogGroup* kr216_runtime = kr216.catalog.find_group("runtime");
    CHECK(kr216_runtime != nullptr);
    if (kr216_runtime != nullptr && kr216_runtime->default_item() != nullptr) {
        CHECK_EQ(kr216_runtime->default_item()->units.size(),
                 static_cast<std::size_t>(5));
    }
}

// ---------------------------------------------------------------------------
// Fixture catalog parsing and validation
// ---------------------------------------------------------------------------

KRDBG_TEST(target_catalog_parses_and_validates_a_fixture) {
    Fixture fixture;
    const tc::TargetCatalogLoadResult loaded = fixture.load();
    CHECK(loaded.ok);
    CHECK(loaded.diagnostics.empty());
    const tc::TargetCatalog& catalog = loaded.catalog;
    CHECK_EQ(catalog.target, std::string("kr232"));
    CHECK_EQ(catalog.directory, fixture.temp.text());
    CHECK_EQ(catalog.memory_regions.size(), static_cast<std::size_t>(2));
    CHECK_EQ(catalog.groups.size(), static_cast<std::size_t>(3));
    CHECK_EQ(catalog.examples.size(), static_cast<std::size_t>(1));

    const tc::TargetCatalogGroup* runtime = catalog.find_group("runtime");
    CHECK(runtime != nullptr);
    if (runtime != nullptr) {
        CHECK(runtime->default_item() != nullptr);
        CHECK_EQ(runtime->default_item()->id, std::string("standard"));
        CHECK_EQ(runtime->default_item()->fallback, std::string("full"));
        CHECK_EQ(runtime->default_items().size(), static_cast<std::size_t>(1));
    }
    const tc::TargetCatalogGroup* libraries = catalog.find_group("libraries");
    CHECK(libraries != nullptr);
    if (libraries != nullptr) {
        CHECK_EQ(libraries->default_items().size(), static_cast<std::size_t>(1));
        CHECK_EQ(libraries->default_items().front()->id, std::string("x"));
    }
    CHECK(catalog.find_item("standard") != nullptr);
    CHECK(catalog.find_item("runtime", "full") != nullptr);
    CHECK(catalog.find_item("nope") == nullptr);
    CHECK(catalog.supports_optimization("-Os"));
    CHECK(!catalog.supports_optimization("-O3"));
    CHECK(catalog.supports_source_extension("src/main.cpp"));
    CHECK(catalog.supports_source_extension("SRC/MAIN.C"));
    CHECK(!catalog.supports_source_extension("src/main.txt"));
    CHECK_EQ(catalog.asset_path("runtime/std.c"),
             (fixture.temp.path / "runtime" / "std.c").generic_string());
    CHECK(catalog.has_boot_groups());
}

KRDBG_TEST(target_catalog_omits_missing_examples_with_a_warning) {
    Fixture fixture;
    constexpr std::string_view examples = R"json([
      { "label": "Present", "path": "examples/hello.c", "description": "there" },
      { "label": "Absent", "path": "examples/missing.c", "description": "gone" }
    ])json";
    const tc::TargetCatalogLoadResult loaded =
        fixture.load(kDefaultGroups, kDefaultRegions, examples);
    CHECK(loaded.ok);
    CHECK_EQ(loaded.catalog.examples.size(), static_cast<std::size_t>(1));
    if (!loaded.catalog.examples.empty()) {
        CHECK_EQ(loaded.catalog.examples.front().label, std::string("Present"));
    }
    CHECK(loaded.diagnostics.contains(tc::TargetCatalogCode::ExampleMissing));
    CHECK_EQ(loaded.diagnostics.warning_count(), static_cast<std::size_t>(1));
    CHECK_EQ(loaded.diagnostics.error_count(), static_cast<std::size_t>(0));
}

KRDBG_TEST(target_catalog_rejects_unknown_fields_and_bad_shape) {
    Fixture fixture;
    auto load_json = [&fixture](const std::string& json) {
        const std::string file = fixture.write_catalog(json);
        return tc::load_target_catalog(file);
    };

    // Unknown fields at every level.
    {
        std::string json = fixture.catalog_json();
        json.insert(json.find("\"format\""), "\"mystery\": 1,\n  ");
        const tc::TargetCatalogLoadResult loaded = load_json(json);
        CHECK(!loaded.ok);
        CHECK(loaded.diagnostics.contains(tc::TargetCatalogCode::UnknownField));
        bool named = false;
        for (const tc::TargetCatalogDiagnostic& d : loaded.diagnostics.items) {
            if (d.code == tc::TargetCatalogCode::UnknownField &&
                d.field == "mystery") {
                named = true;
                CHECK(tc::format_catalog_diagnostic(d, loaded.file).find("mystery") !=
                      std::string::npos);
            }
        }
        CHECK(named);
    }
    {
        std::string groups = std::string(kDefaultGroups);
        groups.insert(groups.find("\"id\": \"runtime\""), "\"unexpected\": true, ");
        const tc::TargetCatalogLoadResult loaded =
            fixture.load(groups);
        CHECK(!loaded.ok);
        CHECK(loaded.diagnostics.contains(tc::TargetCatalogCode::UnknownField));
    }
    {
        std::string groups = std::string(kDefaultGroups);
        groups.insert(groups.find("\"path\": \"runtime/std.c\""),
                      "\"weird\": 1, ");
        const tc::TargetCatalogLoadResult loaded = fixture.load(groups);
        CHECK(!loaded.ok);
        CHECK(loaded.diagnostics.contains(tc::TargetCatalogCode::UnknownField));
    }
    {
        std::string regions = std::string(kDefaultRegions);
        regions.insert(regions.find("\"id\": \"kernel\""), "\"extra\": true, ");
        const tc::TargetCatalogLoadResult loaded =
            fixture.load(kDefaultGroups, regions);
        CHECK(!loaded.ok);
        CHECK(loaded.diagnostics.contains(tc::TargetCatalogCode::UnknownField));
    }
    {
        const tc::TargetCatalogLoadResult loaded = load_json("not json");
        CHECK(!loaded.ok);
        CHECK(loaded.diagnostics.contains(tc::TargetCatalogCode::JsonInvalid));
    }
    {
        const tc::TargetCatalogLoadResult loaded = load_json("[1, 2]");
        CHECK(!loaded.ok);
        CHECK(loaded.diagnostics.contains(tc::TargetCatalogCode::RootNotObject));
    }
    {
        const tc::TargetCatalogLoadResult loaded = load_json(
            R"json({"format":"wrong","version":1,"target":"kr232"})json");
        CHECK(!loaded.ok);
        CHECK(loaded.diagnostics.contains(
            tc::TargetCatalogCode::UnsupportedFormat));
    }
    {
        std::string json = fixture.catalog_json();
        const std::string from = "\"version\": 1";
        json.replace(json.find(from), from.size(), "\"version\": 2");
        const tc::TargetCatalogLoadResult loaded = load_json(json);
        CHECK(!loaded.ok);
        CHECK(loaded.diagnostics.contains(
            tc::TargetCatalogCode::UnsupportedVersion));
    }
    {
        std::string json = fixture.catalog_json();
        json.replace(json.find("\"target\": \"kr232\""),
                     std::string("\"target\": \"kr232\"").size(),
                     "\"target\": \"kr64\"");
        const tc::TargetCatalogLoadResult loaded = load_json(json);
        CHECK(!loaded.ok);
        CHECK(loaded.diagnostics.contains(tc::TargetCatalogCode::InvalidTarget));
    }
    {
        std::string json = fixture.catalog_json();
        json.replace(json.find("\"project_extension\": \".kr232proj\""),
                     std::string("\"project_extension\": \".kr232proj\"").size(),
                     "\"project_extension\": \".kr32proj\"");
        const tc::TargetCatalogLoadResult loaded = load_json(json);
        CHECK(!loaded.ok);
        CHECK(loaded.diagnostics.contains(tc::TargetCatalogCode::TargetMismatch));
    }
    {
        std::string json = fixture.catalog_json();
        json.replace(json.find("\"default_optimization\": \"-O2\""),
                     std::string("\"default_optimization\": \"-O2\"").size(),
                     "\"default_optimization\": \"-O3\"");
        const tc::TargetCatalogLoadResult loaded = load_json(json);
        CHECK(!loaded.ok);
        CHECK(loaded.diagnostics.contains(
            tc::TargetCatalogCode::UnsupportedOptimization));
    }
}

KRDBG_TEST(target_catalog_rejects_duplicate_and_dangling_ids) {
    Fixture fixture;

    // Duplicate group id.
    {
        std::string groups = std::string(kDefaultGroups);
        groups.erase(groups.find_last_of(']'));
        groups += R"json(,
      { "id": "runtime", "label": "Again", "section": "libraries", "selection": "one",
        "items": [ { "id": "alt", "label": "Alt", "description": "", "units": [ { "path": "runtime/std.c", "kind": "source" } ] } ] }
    ])json";
        const tc::TargetCatalogLoadResult loaded = fixture.load(groups);
        CHECK(!loaded.ok);
        CHECK(loaded.diagnostics.contains(
            tc::TargetCatalogCode::DuplicateGroup));
    }
    // Duplicate item id across groups.
    {
        std::string groups = std::string(kDefaultGroups);
        groups.insert(groups.find("\"id\": \"y\""), "\"id\": \"x\", \"label\": \"Dup\", \"description\": \"\", ");
        // The insertion above creates "id": "x", "label": "Dup", "description": "", "label": "Y", ...
        // which the JSON parser rejects as a duplicate key; use a clean replacement instead.
        groups = std::string(kDefaultGroups);
        groups.replace(groups.find("\"id\": \"y\""), std::string("\"id\": \"y\"").size(),
                       "\"id\": \"x\"");
        const tc::TargetCatalogLoadResult loaded = fixture.load(groups);
        CHECK(!loaded.ok);
        CHECK(loaded.diagnostics.contains(tc::TargetCatalogCode::DuplicateItem));
    }
    // Dangling fallback.
    {
        std::string groups = std::string(kDefaultGroups);
        groups.replace(groups.find("\"fallback\": \"full\""),
                       std::string("\"fallback\": \"full\"").size(),
                       "\"fallback\": \"ghost\"");
        const tc::TargetCatalogLoadResult loaded = fixture.load(groups);
        CHECK(!loaded.ok);
        CHECK(loaded.diagnostics.contains(
            tc::TargetCatalogCode::UnknownReference));
    }
    // Dangling requires.
    {
        std::string groups = std::string(kDefaultGroups);
        groups.replace(groups.find("\"units\": [ { \"path\": \"extras/y.c\", \"kind\": \"source\" } ]"),
                       std::string("\"units\": [ { \"path\": \"extras/y.c\", \"kind\": \"source\" } ]").size(),
                       "\"requires\": [\"ghost\"], \"units\": [ { \"path\": \"extras/y.c\", \"kind\": \"source\" } ]");
        const tc::TargetCatalogLoadResult loaded = fixture.load(groups);
        CHECK(!loaded.ok);
        CHECK(loaded.diagnostics.contains(
            tc::TargetCatalogCode::UnknownReference));
    }
}

KRDBG_TEST(target_catalog_validates_selection_metadata) {
    Fixture fixture;

    // required + allow_none is contradictory.
    {
        std::string groups = std::string(kDefaultGroups);
        groups.replace(groups.find("\"selection\": \"one\", \"required\": true,"),
                       std::string("\"selection\": \"one\", \"required\": true,").size(),
                       "\"selection\": \"one\", \"required\": true, \"allow_none\": true,");
        const tc::TargetCatalogLoadResult loaded = fixture.load(groups);
        CHECK(!loaded.ok);
        CHECK(loaded.diagnostics.contains(tc::TargetCatalogCode::Conflict));
    }
    // allow_none on a many group.
    {
        std::string groups = std::string(kDefaultGroups);
        groups.replace(groups.find("\"selection\": \"many\","),
                       std::string("\"selection\": \"many\",").size(),
                       "\"selection\": \"many\", \"allow_none\": true,");
        const tc::TargetCatalogLoadResult loaded = fixture.load(groups);
        CHECK(!loaded.ok);
        CHECK(loaded.diagnostics.contains(tc::TargetCatalogCode::InvalidValue));
    }
    // Two defaults in a one-of group.
    {
        std::string groups = std::string(kDefaultGroups);
        groups.replace(groups.find("\"id\": \"full\", \"label\": \"Full\", \"description\": \"wide runtime\", \"far_calls\": true,"),
                       std::string("\"id\": \"full\", \"label\": \"Full\", \"description\": \"wide runtime\", \"far_calls\": true,").size(),
                       "\"id\": \"full\", \"label\": \"Full\", \"description\": \"wide runtime\", \"default\": true, \"far_calls\": true,");
        const tc::TargetCatalogLoadResult loaded = fixture.load(groups);
        CHECK(!loaded.ok);
        CHECK(loaded.diagnostics.contains(tc::TargetCatalogCode::InvalidValue));
    }
    // Unknown section and selection.
    {
        std::string groups = std::string(kDefaultGroups);
        groups.replace(groups.find("\"section\": \"boot\""),
                       std::string("\"section\": \"boot\"").size(),
                       "\"section\": \"elsewhere\"");
        CHECK(!fixture.load(groups).ok);
    }
    {
        std::string groups = std::string(kDefaultGroups);
        groups.replace(groups.find("\"selection\": \"many\""),
                       std::string("\"selection\": \"many\"").size(),
                       "\"selection\": \"all\"");
        CHECK(!fixture.load(groups).ok);
    }
    // Empty units.
    {
        std::string groups = std::string(kDefaultGroups);
        groups.replace(groups.find("\"units\": [ { \"path\": \"extras/x.c\", \"kind\": \"source\" } ]"),
                       std::string("\"units\": [ { \"path\": \"extras/x.c\", \"kind\": \"source\" } ]").size(),
                       "\"units\": []");
        const tc::TargetCatalogLoadResult loaded = fixture.load(groups);
        CHECK(!loaded.ok);
        CHECK(loaded.diagnostics.contains(tc::TargetCatalogCode::InvalidValue));
    }
    // Unknown unit kind and non-existent asset.
    {
        std::string groups = std::string(kDefaultGroups);
        groups.replace(groups.find("\"path\": \"extras/x.c\", \"kind\": \"source\""),
                       std::string("\"path\": \"extras/x.c\", \"kind\": \"source\"").size(),
                       "\"path\": \"extras/x.c\", \"kind\": \"binary\"");
        CHECK(!fixture.load(groups).ok);
    }
    {
        std::string groups = std::string(kDefaultGroups);
        groups.replace(groups.find("\"path\": \"extras/x.c\""),
                       std::string("\"path\": \"extras/x.c\"").size(),
                       "\"path\": \"extras/missing.c\"");
        const tc::TargetCatalogLoadResult loaded = fixture.load(groups);
        CHECK(!loaded.ok);
        CHECK(loaded.diagnostics.contains(tc::TargetCatalogCode::MissingAsset));
    }
    // Absolute path and escaping path.
    {
        std::string groups = std::string(kDefaultGroups);
        groups.replace(groups.find("\"path\": \"extras/x.c\""),
                       std::string("\"path\": \"extras/x.c\"").size(),
                       "\"path\": \"C:/tmp/x.c\"");
        const tc::TargetCatalogLoadResult loaded = fixture.load(groups);
        CHECK(!loaded.ok);
        CHECK(loaded.diagnostics.contains(tc::TargetCatalogCode::AbsolutePath));
    }
    {
        std::string groups = std::string(kDefaultGroups);
        groups.replace(groups.find("\"path\": \"extras/x.c\""),
                       std::string("\"path\": \"extras/x.c\"").size(),
                       "\"path\": \"../outside.c\"");
        const tc::TargetCatalogLoadResult loaded = fixture.load(groups);
        CHECK(!loaded.ok);
        CHECK(loaded.diagnostics.contains(
            tc::TargetCatalogCode::PathEscapesCatalog));
    }
}

KRDBG_TEST(target_catalog_validates_memory_regions) {
    Fixture fixture;

    // Overlap within one kind.
    {
        constexpr std::string_view regions = R"json([
          { "id": "a", "label": "A", "start": "0x00000000", "size": "0x1000", "kind": "ram" },
          { "id": "b", "label": "B", "start": "0x00000800", "size": "0x1000", "kind": "ram" }
        ])json";
        const tc::TargetCatalogLoadResult loaded =
            fixture.load(kDefaultGroups, regions);
        CHECK(!loaded.ok);
        CHECK(loaded.diagnostics.contains(tc::TargetCatalogCode::Overlap));
    }
    // Different kinds may overlap (a stack window inside RAM is reported at
    // runtime, not declared here; kernel/user/device are separate spaces).
    {
        constexpr std::string_view regions = R"json([
          { "id": "ram", "label": "RAM", "start": "0x00000000", "size": "0x1000", "kind": "ram" },
          { "id": "dev", "label": "Dev", "start": "0x00000800", "size": "0x1000", "kind": "device" }
        ])json";
        CHECK(fixture.load(kDefaultGroups, regions).ok);
    }
    // Invalid hex, zero size and out-of-width ranges.
    for (const char* regions : {
             R"json([{ "id": "a", "label": "A", "start": "0x10", "size": "10", "kind": "ram" }])json",
             R"json([{ "id": "a", "label": "A", "start": "0x0", "size": "0x0", "kind": "ram" }])json",
             R"json([{ "id": "a", "label": "A", "start": "0xFFFFF000", "size": "0x2000", "kind": "ram" }])json",
         }) {
        const tc::TargetCatalogLoadResult loaded =
            fixture.load(kDefaultGroups, regions);
        CHECK(!loaded.ok);
        CHECK(loaded.diagnostics.contains(
            tc::TargetCatalogCode::InvalidRange));
    }
    // Unknown kind.
    {
        constexpr std::string_view regions = R"json([
          { "id": "a", "label": "A", "start": "0x0", "size": "0x10", "kind": "stack" }
        ])json";
        CHECK(!fixture.load(kDefaultGroups, regions).ok);
    }
    // Duplicate region id.
    {
        constexpr std::string_view regions = R"json([
          { "id": "a", "label": "A", "start": "0x0", "size": "0x10", "kind": "ram" },
          { "id": "a", "label": "B", "start": "0x100", "size": "0x10", "kind": "device" }
        ])json";
        const tc::TargetCatalogLoadResult loaded =
            fixture.load(kDefaultGroups, regions);
        CHECK(!loaded.ok);
        CHECK(loaded.diagnostics.contains(
            tc::TargetCatalogCode::DuplicateRegion));
    }
}

KRDBG_TEST(target_catalog_rejects_requires_cycles_and_contradictions) {
    Fixture fixture;

    // A requires B, B requires A.
    {
        std::string groups = std::string(kDefaultGroups);
        groups.replace(groups.find("\"units\": [ { \"path\": \"extras/x.c\", \"kind\": \"source\" } ]"),
                       std::string("\"units\": [ { \"path\": \"extras/x.c\", \"kind\": \"source\" } ]").size(),
                       "\"requires\": [\"y\"], \"units\": [ { \"path\": \"extras/x.c\", \"kind\": \"source\" } ]");
        groups.replace(groups.find("\"units\": [ { \"path\": \"extras/y.c\", \"kind\": \"source\" } ]"),
                       std::string("\"units\": [ { \"path\": \"extras/y.c\", \"kind\": \"source\" } ]").size(),
                       "\"requires\": [\"x\"], \"units\": [ { \"path\": \"extras/y.c\", \"kind\": \"source\" } ]");
        const tc::TargetCatalogLoadResult loaded = fixture.load(groups);
        CHECK(!loaded.ok);
        CHECK(loaded.diagnostics.contains(tc::TargetCatalogCode::Cycle));
    }
    // A requires B and conflicts with B.
    {
        std::string groups = std::string(kDefaultGroups);
        groups.replace(groups.find("\"units\": [ { \"path\": \"extras/x.c\", \"kind\": \"source\" } ]"),
                       std::string("\"units\": [ { \"path\": \"extras/x.c\", \"kind\": \"source\" } ]").size(),
                       "\"requires\": [\"y\"], \"conflicts\": [\"y\"], \"units\": [ { \"path\": \"extras/x.c\", \"kind\": \"source\" } ]");
        const tc::TargetCatalogLoadResult loaded = fixture.load(groups);
        CHECK(!loaded.ok);
        CHECK(loaded.diagnostics.contains(tc::TargetCatalogCode::Conflict));
    }
    // Fallback must be in the same one-of group.
    {
        std::string groups = std::string(kDefaultGroups);
        groups.replace(groups.find("\"fallback\": \"full\""),
                       std::string("\"fallback\": \"full\"").size(),
                       "\"fallback\": \"minimal\"");
        const tc::TargetCatalogLoadResult loaded = fixture.load(groups);
        CHECK(!loaded.ok);
        CHECK(loaded.diagnostics.contains(
            tc::TargetCatalogCode::UnknownReference));
    }
}

KRDBG_TEST(target_catalog_paths_and_address_widths) {
    const std::string prefix = "C:/toolchain/prefix";
    CHECK_EQ(tc::target_catalog_directory_from_prefix(prefix, "kr232"),
             std::string("C:/toolchain/prefix/share/krc/targets/kr232"));
    CHECK_EQ(tc::target_catalog_path_from_prefix(prefix, "kr32"),
             std::string("C:/toolchain/prefix/share/krc/targets/kr32/catalog.json"));
    CHECK_EQ(tc::target_catalog_path_from_prefix(prefix, "kr64"), std::string());
    CHECK_EQ(tc::target_catalog_path_from_sysroot(
                 "C:/toolchain/prefix/share/krc/sysroot", "kr216"),
             std::string("C:/toolchain/prefix/share/krc/targets/kr216/catalog.json"));
    CHECK_EQ(tc::target_catalog_path_from_sysroot("", "kr216"), std::string());
    CHECK_EQ(tc::target_address_bits("kr216"), 16u);
    CHECK_EQ(tc::target_address_bits("kr32"), 32u);
    CHECK_EQ(tc::target_address_bits("kr232"), 32u);
    CHECK_EQ(tc::target_address_bits("kr64"), 0u);

    const tc::TargetCatalogLoadResult missing =
        tc::load_target_catalog("C:/definitely/not/a/catalog.json");
    CHECK(!missing.ok);
    CHECK(missing.diagnostics.contains(tc::TargetCatalogCode::UnreadableFile));
    CHECK(!missing.file.empty());
}

KRDBG_TEST(target_catalog_diagnostics_name_the_catalog_path_and_field) {
    Fixture fixture;
    const std::string file = fixture.write_catalog(
        R"json({"format":"krdbg-target-catalog","version":1,"target":"kr232","mystery":1})json");
    const tc::TargetCatalogLoadResult loaded = tc::load_target_catalog(file);
    CHECK(!loaded.ok);
    bool saw_unknown = false;
    for (const tc::TargetCatalogDiagnostic& diagnostic : loaded.diagnostics.items) {
        if (diagnostic.code == tc::TargetCatalogCode::UnknownField) {
            const std::string text = tc::format_catalog_diagnostic(diagnostic, file);
            CHECK(text.find(file) != std::string::npos);
            CHECK(text.find("mystery") != std::string::npos);
            saw_unknown = true;
        }
    }
    CHECK(saw_unknown);
    CHECK_EQ(tc::target_catalog_code_name(tc::TargetCatalogCode::MissingAsset),
             std::string_view("missing_asset"));
    CHECK_EQ(tc::target_catalog_code_name(tc::TargetCatalogCode::Overlap),
             std::string_view("overlap"));
}
