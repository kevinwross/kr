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

std::string overlay_text(std::string_view target, std::string_view members = {}) {
    std::string json =
        R"json({"format":"krdbg-target-catalog-overlay","version":1,"target":")json";
    json += target;
    json += "\"";
    if (!members.empty()) {
        json += ",";
        json += members;
    }
    json += "}";
    return json;
}

// Loads the fixture's base catalog with the user/project overlay text written
// to the fixture's conventional layer locations.
tc::TargetCatalogLayeredLoadResult load_fixture_layers(
    Fixture& fixture, std::string_view user_overlay = {},
    std::string_view project_overlay = {}) {
    tc::TargetCatalogLayerPaths layers;
    layers.toolchain = fixture.write_catalog(fixture.catalog_json());
    if (!user_overlay.empty()) {
        fixture.temp.write("user/overlay.json", user_overlay);
        layers.user.file =
            (fixture.temp.path / "user" / "overlay.json").generic_string();
    }
    if (!project_overlay.empty()) {
        fixture.temp.write("project/.krdbg/targets/kr232/overlay.json",
                           project_overlay);
        layers.project = tc::target_catalog_project_overlay_layer(
            (fixture.temp.path / "project").generic_string(), "kr232");
    }
    return tc::load_target_catalog_layers(layers);
}

std::string layer_asset(const std::filesystem::path& root,
                        std::string_view relative) {
    return (root / std::filesystem::path(std::string(relative)))
        .lexically_normal()
        .generic_string();
}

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
        CHECK_EQ(runtime->items.size(), static_cast<std::size_t>(2));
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
            CHECK_EQ(standard->user_units.size(), static_cast<std::size_t>(3));
            if (standard->user_units.size() == 3) {
                CHECK_EQ(standard->user_units[0].path,
                         std::string("runtime/crt0_user.s"));
                CHECK_EQ(standard->user_units[1].path,
                         std::string("runtime/libc_user.c"));
                CHECK_EQ(standard->user_units[2].path,
                         std::string("runtime/syscall.s"));
            }
            for (const tc::TargetCatalogUnit& unit : standard->user_units) {
                CHECK(std::filesystem::is_regular_file(
                    catalog.asset_path(unit.path)));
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
            CHECK_EQ(full->user_units.size(), static_cast<std::size_t>(5));
            if (full->user_units.size() == 5) {
                CHECK_EQ(full->user_units[0].path,
                         std::string("runtime/crt0_user.s"));
                CHECK_EQ(full->user_units[1].path,
                         std::string("runtime/libc_full.c"));
                CHECK_EQ(full->user_units[2].path,
                         std::string("runtime/fileio_user.s"));
                CHECK_EQ(full->user_units[3].path,
                         std::string("runtime/eh_user.s"));
                CHECK_EQ(full->user_units[4].path,
                         std::string("runtime/syscall.s"));
            }
            for (const tc::TargetCatalogUnit& unit : full->user_units) {
                CHECK(std::filesystem::is_regular_file(
                    catalog.asset_path(unit.path)));
            }
        }
    }

    const tc::TargetCatalogGroup* user_runtime =
        catalog.find_group("user_runtime");
    CHECK(user_runtime != nullptr);
    if (user_runtime != nullptr) {
        CHECK(user_runtime->selection == tc::TargetCatalogSelection::Many);
        CHECK(!user_runtime->required);
        CHECK_EQ(user_runtime->items.size(), static_cast<std::size_t>(1));
        const std::vector<const tc::TargetCatalogItem*> defaults =
            user_runtime->default_items();
        CHECK_EQ(defaults.size(), static_cast<std::size_t>(1));
        const tc::TargetCatalogItem* user =
            defaults.empty() ? nullptr : defaults.front();
        CHECK(user != nullptr);
        if (user != nullptr) {
            CHECK_EQ(user->id, std::string("user"));
            CHECK(user->is_default);
            CHECK(!user->far_calls);
            CHECK_EQ(user->units.size(), static_cast<std::size_t>(2));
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
        if (const tc::TargetCatalogItem* display = libraries->find_item("display")) {
            CHECK_EQ(display->user_units.size(), static_cast<std::size_t>(2));
            if (display->user_units.size() == 2) {
                CHECK_EQ(display->user_units[0].path,
                         std::string("runtime/display.c"));
                CHECK_EQ(display->user_units[1].path,
                         std::string("runtime/display_call_user.s"));
            }
            for (const tc::TargetCatalogUnit& unit : display->user_units) {
                CHECK(std::filesystem::is_regular_file(
                    catalog.asset_path(unit.path)));
            }
        }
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
    // Owner decision G-263(b): KR32 OS/BIOS loading is retired; the shipped
    // catalog deliberately declares no boot group.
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

    // Owner decision G-263(c): KR216 has no kernel/privilege split, so it
    // deliberately declares no boot group.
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
    // The KR216-only required printf group: Standard is the default full
    // formatter; Minimal is the compact literal-fallback subset.
    const tc::TargetCatalogGroup* kr216_printf =
        kr216.catalog.find_group("printf");
    CHECK(kr216_printf != nullptr);
    if (kr216_printf != nullptr) {
        CHECK(kr216_printf->required);
        CHECK(kr216_printf->selection == tc::TargetCatalogSelection::One);
        CHECK(!kr216_printf->allow_none);
        CHECK_EQ(kr216_printf->items.size(), static_cast<std::size_t>(2));
        const tc::TargetCatalogItem* standard =
            kr216_printf->default_item();
        CHECK(standard != nullptr);
        if (standard != nullptr) {
            CHECK_EQ(standard->id, std::string("printf-standard"));
            CHECK(standard->is_default);
            CHECK_EQ(standard->units.size(), static_cast<std::size_t>(1));
            if (!standard->units.empty()) {
                CHECK_EQ(standard->units.front().path,
                         std::string("runtime/printf_standard.c"));
                CHECK_EQ(standard->units.front().kind,
                         tc::TargetCatalogUnitKind::Source);
                CHECK(std::filesystem::is_regular_file(
                    kr216.catalog.asset_path(standard->units.front())));
            }
        }
        const tc::TargetCatalogItem* minimal =
            kr216_printf->find_item("printf-minimal");
        CHECK(minimal != nullptr);
        if (minimal != nullptr) {
            CHECK(!minimal->is_default);
            CHECK_EQ(minimal->units.size(), static_cast<std::size_t>(1));
            if (!minimal->units.empty()) {
                CHECK_EQ(minimal->units.front().path,
                         std::string("runtime/printf_minimal.c"));
                CHECK_EQ(minimal->units.front().kind,
                         tc::TargetCatalogUnitKind::Source);
                CHECK(std::filesystem::is_regular_file(
                    kr216.catalog.asset_path(minimal->units.front())));
            }
        }
        CHECK_EQ(kr216_printf->default_items().size(),
                 static_cast<std::size_t>(1));
    }
    pm::Project defaulted;
    defaulted.target = "kr216";
    const pm::Diagnostics diagnostics =
        pm::apply_catalog_defaults(defaulted, kr216.catalog);
    CHECK(!diagnostics.has_errors());
    CHECK_EQ(defaulted.selections.single("runtime"),
             std::string("standard"));
    CHECK_EQ(defaulted.selections.single("printf"),
             std::string("printf-standard"));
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

// ---------------------------------------------------------------------------
// User/project catalog overlays
// ---------------------------------------------------------------------------

KRDBG_TEST(target_catalog_overlay_merges_by_id_adds_items_groups_and_regions) {
    Fixture fixture;
    fixture.temp.write("user/runtime/user.c", "int user_runtime;\n");
    fixture.temp.write("user/runtime/pstd.c", "int pstandard;\n");
    fixture.temp.write("user/runtime/pmin.c", "int pminimal;\n");
    fixture.temp.write("user/extra/mylib.c", "int mylib;\n");
    fixture.temp.write("user/examples/added.c",
                       "int main(void) { return 0; }\n");
    const std::string overlay = overlay_text("kr232", R"json("groups":[
        {"id":"runtime","items":[
          {"id":"standard","description":"user standard override"},
          {"id":"userrt","label":"User runtime","description":"added by user",
           "units":[{"path":"runtime/user.c","kind":"source"}]}
        ]},
        {"id":"printf","label":"Printf","section":"libraries","selection":"one","required":true,
         "items":[
           {"id":"pstandard","label":"Standard printf","default":true,
            "units":[{"path":"runtime/pstd.c","kind":"source"}]},
           {"id":"pminimal","label":"Minimal printf",
            "units":[{"path":"runtime/pmin.c","kind":"source"}]}
         ]},
        {"id":"libraries","items":[
          {"id":"mylib","label":"My library","units":[{"path":"extra/mylib.c","kind":"source"}]}
        ]}
      ],
      "memory":{"regions":[
        {"id":"scratch","label":"Scratch","start":"0x10000000","size":"0x00100000","kind":"ram"}
      ]},
      "examples":[
        {"label":"Added","path":"examples/added.c","description":"added example"}
      ])json");
    const tc::TargetCatalogLayeredLoadResult loaded =
        load_fixture_layers(fixture, overlay);
    CHECK(loaded.ok);
    CHECK_EQ(loaded.diagnostics.error_count(), static_cast<std::size_t>(0));
    CHECK_EQ(loaded.layers.size(), static_cast<std::size_t>(2));
    if (loaded.layers.size() == 2) {
        CHECK(loaded.layers[0].kind == tc::TargetCatalogLayerKind::Toolchain);
        CHECK(loaded.layers[1].kind == tc::TargetCatalogLayerKind::User);
        CHECK_EQ(loaded.layers[1].file,
                 (fixture.temp.path / "user" / "overlay.json")
                     .lexically_normal()
                     .generic_string());
        CHECK_EQ(loaded.layers[1].asset_root,
                 (fixture.temp.path / "user")
                     .lexically_normal()
                     .generic_string());
    }
    const tc::TargetCatalog& catalog = loaded.catalog;

    const tc::TargetCatalogGroup* runtime = catalog.find_group("runtime");
    CHECK(runtime != nullptr);
    if (runtime != nullptr) {
        CHECK_EQ(runtime->items.size(), static_cast<std::size_t>(3));
        const tc::TargetCatalogItem* standard = runtime->find_item("standard");
        CHECK(standard != nullptr);
        if (standard != nullptr) {
            CHECK_EQ(standard->label, std::string("Standard"));
            CHECK_EQ(standard->description,
                     std::string("user standard override"));
            CHECK_EQ(standard->units.size(), static_cast<std::size_t>(1));
            if (!standard->units.empty()) {
                CHECK_EQ(standard->units.front().path,
                         std::string("runtime/std.c"));
                CHECK_EQ(catalog.asset_path(standard->units.front()),
                         layer_asset(fixture.temp.path, "runtime/std.c"));
            }
        }
        CHECK(runtime->items[1].id == "full");
        const tc::TargetCatalogItem* userrt = runtime->find_item("userrt");
        CHECK(userrt != nullptr);
        if (userrt != nullptr && !userrt->units.empty()) {
            CHECK_EQ(catalog.asset_path(userrt->units.front()),
                     layer_asset(fixture.temp.path, "user/runtime/user.c"));
        }
    }

    const tc::TargetCatalogGroup* printf_group = catalog.find_group("printf");
    CHECK(printf_group != nullptr);
    CHECK_EQ(catalog.groups.size(), static_cast<std::size_t>(4));
    if (!catalog.groups.empty()) {
        CHECK_EQ(catalog.groups.back().id, std::string("printf"));
    }
    if (printf_group != nullptr) {
        CHECK(printf_group->required);
        CHECK(printf_group->selection == tc::TargetCatalogSelection::One);
        const tc::TargetCatalogItem* pstandard = printf_group->default_item();
        CHECK(pstandard != nullptr);
        if (pstandard != nullptr) {
            CHECK_EQ(pstandard->id, std::string("pstandard"));
        }
        const tc::TargetCatalogItem* pminimal =
            printf_group->find_item("pminimal");
        CHECK(pminimal != nullptr);
        if (pminimal != nullptr && !pminimal->units.empty()) {
            CHECK_EQ(catalog.asset_path(pminimal->units.front()),
                     layer_asset(fixture.temp.path, "user/runtime/pmin.c"));
        }
    }

    const tc::TargetCatalogGroup* libraries = catalog.find_group("libraries");
    CHECK(libraries != nullptr);
    if (libraries != nullptr) {
        CHECK_EQ(libraries->items.size(), static_cast<std::size_t>(3));
        CHECK(libraries->items[2].id == "mylib");
        CHECK(!libraries->items[2].is_default);
        if (!libraries->items[2].units.empty()) {
            CHECK_EQ(catalog.asset_path(libraries->items[2].units.front()),
                     layer_asset(fixture.temp.path, "user/extra/mylib.c"));
        }
    }

    CHECK_EQ(catalog.memory_regions.size(), static_cast<std::size_t>(3));
    if (catalog.memory_regions.size() == 3) {
        CHECK_EQ(catalog.memory_regions[2].id, std::string("scratch"));
        CHECK_EQ(catalog.memory_regions[2].start,
                 static_cast<std::uint64_t>(0x10000000));
    }
    CHECK_EQ(catalog.examples.size(), static_cast<std::size_t>(2));
    if (catalog.examples.size() == 2) {
        CHECK_EQ(catalog.examples[1].label, std::string("Added"));
        CHECK_EQ(catalog.asset_path(catalog.examples[1]),
                 layer_asset(fixture.temp.path, "user/examples/added.c"));
    }
}

KRDBG_TEST(target_catalog_overlay_precedence_project_over_user_over_toolchain) {
    Fixture fixture;
    fixture.temp.write("user/runtime/shared.c", "int shared_user;\n");
    fixture.temp.write("project/src/proj.c", "int proj;\n");
    const std::string user = overlay_text("kr232", R"json("groups":[
        {"id":"runtime","items":[
          {"id":"standard","description":"user desc"},
          {"id":"shared","label":"User shared","units":[{"path":"runtime/shared.c","kind":"source"}]}
        ]}])json");
    const std::string project = overlay_text("kr232", R"json("groups":[
        {"id":"runtime","items":[
          {"id":"standard","description":"project desc"},
          {"id":"shared","label":"Project shared"}
        ]},
        {"id":"libraries","items":[
          {"id":"projlib","label":"Project lib","units":[{"path":"src/proj.c","kind":"source"}]}
        ]}])json");
    const tc::TargetCatalogLayeredLoadResult loaded =
        load_fixture_layers(fixture, user, project);
    CHECK(loaded.ok);
    CHECK_EQ(loaded.layers.size(), static_cast<std::size_t>(3));
    if (loaded.layers.size() == 3) {
        CHECK(loaded.layers[0].kind == tc::TargetCatalogLayerKind::Toolchain);
        CHECK(loaded.layers[1].kind == tc::TargetCatalogLayerKind::User);
        CHECK(loaded.layers[2].kind == tc::TargetCatalogLayerKind::Project);
        CHECK_EQ(loaded.layers[2].asset_root,
                 (fixture.temp.path / "project")
                     .lexically_normal()
                     .generic_string());
    }
    const tc::TargetCatalog& catalog = loaded.catalog;
    const tc::TargetCatalogItem* standard =
        catalog.find_item("runtime", "standard");
    CHECK(standard != nullptr);
    if (standard != nullptr) {
        CHECK_EQ(standard->description, std::string("project desc"));
        CHECK_EQ(standard->label, std::string("Standard"));
    }
    const tc::TargetCatalogItem* shared =
        catalog.find_item("runtime", "shared");
    CHECK(shared != nullptr);
    if (shared != nullptr) {
        CHECK_EQ(shared->label, std::string("Project shared"));
        CHECK_EQ(shared->units.size(), static_cast<std::size_t>(1));
        if (!shared->units.empty()) {
            CHECK_EQ(shared->units.front().path,
                     std::string("runtime/shared.c"));
            // The project patch changed only the label; the unit still comes
            // from the user layer and resolves under the user root.
            CHECK_EQ(catalog.asset_path(shared->units.front()),
                     layer_asset(fixture.temp.path, "user/runtime/shared.c"));
        }
    }
    const tc::TargetCatalogItem* projlib =
        catalog.find_item("libraries", "projlib");
    CHECK(projlib != nullptr);
    if (projlib != nullptr && !projlib->units.empty()) {
        CHECK_EQ(catalog.asset_path(projlib->units.front()),
                 layer_asset(fixture.temp.path, "project/src/proj.c"));
    }
}

KRDBG_TEST(target_catalog_overlay_assets_resolve_inside_their_layer_root) {
    Fixture fixture;
    fixture.temp.write("user/runtime/inner.c", "int inner;\n");
    fixture.temp.write("project/src/extra.c", "int extra;\n");
    const std::string user = overlay_text("kr232",
        R"json("groups":[{"id":"libraries","items":[{"id":"innerlib","label":"Inner","units":[{"path":"runtime/inner.c","kind":"source"}]}]}])json");
    const std::string project = overlay_text("kr232",
        R"json("groups":[{"id":"libraries","items":[{"id":"extralib","label":"Extra","units":[{"path":"src/extra.c","kind":"source"}]}]}])json");
    const tc::TargetCatalogLayeredLoadResult loaded =
        load_fixture_layers(fixture, user, project);
    CHECK(loaded.ok);
    const tc::TargetCatalogItem* inner =
        loaded.catalog.find_item("libraries", "innerlib");
    const tc::TargetCatalogItem* extra =
        loaded.catalog.find_item("libraries", "extralib");
    CHECK(inner != nullptr);
    CHECK(extra != nullptr);
    if (inner != nullptr && !inner->units.empty()) {
        CHECK_EQ(inner->units.front().asset_root,
                 (fixture.temp.path / "user")
                     .lexically_normal()
                     .generic_string());
        CHECK_EQ(loaded.catalog.asset_path(inner->units.front()),
                 layer_asset(fixture.temp.path, "user/runtime/inner.c"));
    }
    if (extra != nullptr && !extra->units.empty()) {
        CHECK_EQ(extra->units.front().asset_root,
                 (fixture.temp.path / "project")
                     .lexically_normal()
                     .generic_string());
        CHECK_EQ(loaded.catalog.asset_path(extra->units.front()),
                 layer_asset(fixture.temp.path, "project/src/extra.c"));
    }
}

KRDBG_TEST(target_catalog_overlay_validation_runs_after_all_layers) {
    Fixture fixture;
    fixture.temp.write("user/runtime/u.c", "int u;\n");
    fixture.temp.write("project/src/p.c", "int p;\n");
    const std::string user = overlay_text("kr232", R"json("groups":[
        {"id":"libraries","items":[
          {"id":"userlib","label":"User lib","requires":["projlib"],
           "units":[{"path":"runtime/u.c","kind":"source"}]}
        ]}])json");
    const std::string project = overlay_text("kr232", R"json("groups":[
        {"id":"libraries","items":[
          {"id":"projlib","label":"Project lib","units":[{"path":"src/p.c","kind":"source"}]}
        ]}])json");
    const tc::TargetCatalogLayeredLoadResult ok =
        load_fixture_layers(fixture, user, project);
    CHECK(ok.ok);
    const tc::TargetCatalogItem* userlib =
        ok.catalog.find_item("libraries", "userlib");
    CHECK(userlib != nullptr);
    if (userlib != nullptr) {
        CHECK(userlib->requires_items ==
              std::vector<std::string>({"projlib"}));
        if (!userlib->units.empty()) {
            CHECK_EQ(ok.catalog.asset_path(userlib->units.front()),
                     layer_asset(fixture.temp.path, "user/runtime/u.c"));
        }
    }

    // Without the project layer the user layer's reference is dangling; the
    // final validation attributes it to the user overlay file.
    Fixture missing_project;
    missing_project.temp.write("user/runtime/u.c", "int u;\n");
    const tc::TargetCatalogLayeredLoadResult bad =
        load_fixture_layers(missing_project, user);
    CHECK(!bad.ok);
    CHECK(bad.diagnostics.contains(tc::TargetCatalogCode::UnknownReference));
    CHECK(bad.catalog.groups.empty());
    CHECK(bad.layers.empty());
    bool attributed = false;
    for (const tc::TargetCatalogDiagnostic& diagnostic :
         bad.diagnostics.items) {
        if (diagnostic.code != tc::TargetCatalogCode::UnknownReference) {
            continue;
        }
        CHECK_EQ(diagnostic.file,
                 (missing_project.temp.path / "user" / "overlay.json")
                     .lexically_normal()
                     .generic_string());
        CHECK(tc::format_catalog_diagnostic(diagnostic).find("user") !=
              std::string::npos);
        attributed = true;
    }
    CHECK(attributed);
}

KRDBG_TEST(target_catalog_overlay_rejects_target_and_group_identity_changes) {
    Fixture fixture;
    const std::string base_file = fixture.write_catalog(fixture.catalog_json());
    fixture.temp.write("user/overlay.json", overlay_text("kr32"));
    tc::TargetCatalogLayerPaths layers;
    layers.toolchain = base_file;
    layers.user.file =
        (fixture.temp.path / "user" / "overlay.json").generic_string();
    const tc::TargetCatalogLayeredLoadResult mismatch =
        tc::load_target_catalog_layers(layers);
    CHECK(!mismatch.ok);
    CHECK(mismatch.diagnostics.contains(tc::TargetCatalogCode::TargetMismatch));

    Fixture section_fixture;
    const tc::TargetCatalogLayeredLoadResult section =
        load_fixture_layers(section_fixture,
                            overlay_text("kr232",
                                         R"json("groups":[{"id":"runtime","section":"boot"}])json"));
    CHECK(!section.ok);
    CHECK(section.diagnostics.contains(tc::TargetCatalogCode::Conflict));

    Fixture selection_fixture;
    const tc::TargetCatalogLayeredLoadResult selection =
        load_fixture_layers(selection_fixture,
                            overlay_text("kr232",
                                         R"json("groups":[{"id":"runtime","selection":"many"}])json"));
    CHECK(!selection.ok);
    CHECK(selection.diagnostics.contains(tc::TargetCatalogCode::Conflict));

    Fixture label_fixture;
    const tc::TargetCatalogLayeredLoadResult empty_label =
        load_fixture_layers(label_fixture,
                            overlay_text("kr232",
                                         R"json("groups":[{"id":"runtime","label":""}])json"));
    CHECK(!empty_label.ok);
    CHECK(empty_label.diagnostics.contains(
        tc::TargetCatalogCode::InvalidValue));
}

KRDBG_TEST(target_catalog_overlay_revalidates_defaults_duplicates_and_refs) {
    Fixture defaults;
    const tc::TargetCatalogLayeredLoadResult two_defaults =
        load_fixture_layers(defaults,
                            overlay_text("kr232",
                                         R"json("groups":[{"id":"runtime","items":[{"id":"full","default":true}]}])json"));
    CHECK(!two_defaults.ok);
    CHECK(two_defaults.diagnostics.contains(
        tc::TargetCatalogCode::InvalidValue));
    bool default_message = false;
    for (const tc::TargetCatalogDiagnostic& diagnostic :
         two_defaults.diagnostics.items) {
        if (diagnostic.message.find("at most one item as default") !=
            std::string::npos) {
            default_message = true;
        }
    }
    CHECK(default_message);

    Fixture group_conflict;
    const tc::TargetCatalogLayeredLoadResult bad_group =
        load_fixture_layers(group_conflict,
                            overlay_text("kr232",
                                         R"json("groups":[{"id":"runtime","required":true,"allow_none":true}])json"));
    CHECK(!bad_group.ok);
    CHECK(bad_group.diagnostics.contains(tc::TargetCatalogCode::Conflict));

    Fixture duplicate;
    duplicate.temp.write("user/runtime/std.c", "int dup;\n");
    const tc::TargetCatalogLayeredLoadResult dup =
        load_fixture_layers(duplicate,
                            overlay_text("kr232",
                                         R"json("groups":[{"id":"runtime","items":[{"id":"x","label":"X","units":[{"path":"runtime/std.c","kind":"source"}]}]}])json"));
    CHECK(!dup.ok);
    CHECK(dup.diagnostics.contains(tc::TargetCatalogCode::DuplicateItem));

    Fixture reference;
    reference.temp.write("user/extras/x.c", "int x;\n");
    const tc::TargetCatalogLayeredLoadResult dangling =
        load_fixture_layers(reference,
                            overlay_text("kr232",
                                         R"json("groups":[{"id":"libraries","items":[{"id":"newlib","label":"New","requires":["ghost"],"units":[{"path":"extras/x.c","kind":"source"}]}]}])json"));
    CHECK(!dangling.ok);
    CHECK(dangling.diagnostics.contains(
        tc::TargetCatalogCode::UnknownReference));

    Fixture duplicate_group;
    const tc::TargetCatalogLayeredLoadResult dup_group =
        load_fixture_layers(duplicate_group,
                            overlay_text("kr232",
                                         R"json("groups":[{"id":"runtime"},{"id":"runtime","required":false}])json"));
    CHECK(!dup_group.ok);
    CHECK(dup_group.diagnostics.contains(
        tc::TargetCatalogCode::DuplicateGroup));

    Fixture duplicate_item;
    duplicate_item.temp.write("user/runtime/std.c", "int dup;\n");
    const tc::TargetCatalogLayeredLoadResult dup_item =
        load_fixture_layers(duplicate_item,
                            overlay_text("kr232",
                                         R"json("groups":[{"id":"runtime","items":[{"id":"standard","description":"one"},{"id":"standard","description":"two"}]}])json"));
    CHECK(!dup_item.ok);
    CHECK(dup_item.diagnostics.contains(
        tc::TargetCatalogCode::DuplicateItem));
}

KRDBG_TEST(target_catalog_overlay_rejects_overlaps_and_asset_escapes) {
    Fixture overlap;
    const tc::TargetCatalogLayeredLoadResult overlapped =
        load_fixture_layers(overlap,
                            overlay_text("kr232",
                                         R"json("memory":{"regions":[{"id":"kernel2","label":"Kernel 2","start":"0x04000000","size":"0x00100000","kind":"kernel"}]})json"));
    CHECK(!overlapped.ok);
    CHECK(overlapped.diagnostics.contains(tc::TargetCatalogCode::Overlap));

    Fixture escape;
    escape.temp.write("escape.c", "int escape;\n");
    const tc::TargetCatalogLayeredLoadResult escaped =
        load_fixture_layers(escape,
                            overlay_text("kr232",
                                         R"json("groups":[{"id":"libraries","items":[{"id":"evil","label":"Evil","units":[{"path":"../escape.c","kind":"source"}]}]}])json"));
    CHECK(!escaped.ok);
    CHECK(escaped.diagnostics.contains(
        tc::TargetCatalogCode::PathEscapesCatalog));

    Fixture absolute;
    const tc::TargetCatalogLayeredLoadResult absolute_path =
        load_fixture_layers(absolute,
                            overlay_text("kr232",
                                         R"json("groups":[{"id":"libraries","items":[{"id":"abs","label":"Abs","units":[{"path":"C:/abs.c","kind":"source"}]}]}])json"));
    CHECK(!absolute_path.ok);
    CHECK(absolute_path.diagnostics.contains(
        tc::TargetCatalogCode::AbsolutePath));

    Fixture missing;
    const tc::TargetCatalogLayeredLoadResult missing_asset =
        load_fixture_layers(missing,
                            overlay_text("kr232",
                                         R"json("groups":[{"id":"libraries","items":[{"id":"gone","label":"Gone","units":[{"path":"runtime/nope.c","kind":"source"}]}]}])json"));
    CHECK(!missing_asset.ok);
    CHECK(missing_asset.diagnostics.contains(
        tc::TargetCatalogCode::MissingAsset));
}

KRDBG_TEST(target_catalog_overlay_format_errors_and_apply_is_atomic) {
    Fixture fixture;
    const tc::TargetCatalogLoadResult base = fixture.load();
    CHECK(base.ok);
    const std::string overlay_file =
        (fixture.temp.path / "overlay.json").lexically_normal().generic_string();
    const std::string root = fixture.temp.path.lexically_normal().generic_string();

    tc::TargetCatalogDiagnostics format_diagnostics;
    tc::TargetCatalog format_result;
    CHECK(!tc::apply_target_catalog_overlay(
        base.catalog,
        R"json({"format":"krdbg-target-catalog","version":1,"target":"kr232"})json",
        overlay_file, root, format_result, format_diagnostics));
    CHECK(format_diagnostics.contains(
        tc::TargetCatalogCode::UnsupportedFormat));

    tc::TargetCatalogDiagnostics version_diagnostics;
    tc::TargetCatalog version_result;
    CHECK(!tc::apply_target_catalog_overlay(
        base.catalog,
        R"json({"format":"krdbg-target-catalog-overlay","version":2,"target":"kr232"})json",
        overlay_file, root, version_result, version_diagnostics));
    CHECK(version_diagnostics.contains(
        tc::TargetCatalogCode::UnsupportedVersion));

    tc::TargetCatalogDiagnostics unknown_diagnostics;
    tc::TargetCatalog unknown_result;
    CHECK(!tc::apply_target_catalog_overlay(
        base.catalog, overlay_text("kr232", R"json("mystery":1)json"),
        overlay_file, root, unknown_result, unknown_diagnostics));
    CHECK(unknown_diagnostics.contains(tc::TargetCatalogCode::UnknownField));

    tc::TargetCatalogDiagnostics json_diagnostics;
    tc::TargetCatalog json_result;
    CHECK(!tc::apply_target_catalog_overlay(
        base.catalog, "{not json", overlay_file, root, json_result,
        json_diagnostics));
    CHECK(json_diagnostics.contains(tc::TargetCatalogCode::JsonInvalid));
    CHECK(!json_diagnostics.items.empty());
    if (!json_diagnostics.items.empty()) {
        CHECK_EQ(json_diagnostics.items.front().file, overlay_file);
        CHECK(tc::format_catalog_diagnostic(json_diagnostics.items.front())
                  .find("overlay.json") != std::string::npos);
    }

    // A failing overlays leaves the caller's output model untouched.
    tc::TargetCatalog sentinel;
    sentinel.target = "sentinel";
    tc::TargetCatalogDiagnostics mismatch_diagnostics;
    CHECK(!tc::apply_target_catalog_overlay(
        base.catalog, overlay_text("kr32"), overlay_file, root, sentinel,
        mismatch_diagnostics));
    CHECK(mismatch_diagnostics.contains(
        tc::TargetCatalogCode::TargetMismatch));
    CHECK_EQ(sentinel.target, std::string("sentinel"));

    tc::TargetCatalog merged;
    tc::TargetCatalogDiagnostics ok_diagnostics;
    CHECK(tc::apply_target_catalog_overlay(
        base.catalog,
        overlay_text("kr232",
                     R"json("groups":[{"id":"runtime","items":[{"id":"standard","description":"direct"}]}])json"),
        overlay_file, root, merged, ok_diagnostics));
    CHECK(!ok_diagnostics.has_errors());
    const tc::TargetCatalogItem* standard =
        merged.find_item("runtime", "standard");
    CHECK(standard != nullptr);
    if (standard != nullptr) {
        CHECK_EQ(standard->description, std::string("direct"));
    }
}

KRDBG_TEST(target_catalog_layers_skip_missing_overlays_and_helpers_are_conventional) {
    Fixture fixture;
    const std::string base_file = fixture.write_catalog(fixture.catalog_json());
    tc::TargetCatalogLayerPaths layers;
    layers.toolchain = base_file;
    layers.user.file =
        (fixture.temp.path / "no-such-user-overlay.json").generic_string();
    layers.project.file =
        (fixture.temp.path / "no-such-project" / "overlay.json").generic_string();
    const tc::TargetCatalogLayeredLoadResult loaded =
        tc::load_target_catalog_layers(layers);
    CHECK(loaded.ok);
    CHECK_EQ(loaded.layers.size(), static_cast<std::size_t>(1));
    CHECK_EQ(loaded.diagnostics.error_count(), static_cast<std::size_t>(0));
    CHECK(loaded.catalog.find_group("runtime") != nullptr);
    if (loaded.layers.size() == 1) {
        CHECK(loaded.layers[0].kind == tc::TargetCatalogLayerKind::Toolchain);
        CHECK_EQ(loaded.layers[0].asset_root,
                 fixture.temp.path.lexically_normal().generic_string());
    }

    CHECK_EQ(tc::target_catalog_project_overlay_path("C:/work/app", "kr216"),
             std::string("C:/work/app/.krdbg/targets/kr216/overlay.json"));
    CHECK_EQ(tc::target_catalog_user_overlay_path("C:/config/krdbg", "kr32"),
             std::string("C:/config/krdbg/targets/kr32/overlay.json"));
    CHECK(tc::target_catalog_project_overlay_path("", "kr32").empty());
    CHECK(tc::target_catalog_user_overlay_path("C:/config/krdbg", "kr64")
              .empty());

    const tc::TargetCatalogOverlayLayer user_layer =
        tc::target_catalog_user_overlay_layer("C:/config/krdbg", "kr232");
    CHECK_EQ(user_layer.file,
             std::string("C:/config/krdbg/targets/kr232/overlay.json"));
    CHECK(user_layer.asset_root.empty());
    const tc::TargetCatalogOverlayLayer project_layer =
        tc::target_catalog_project_overlay_layer("C:/work/app", "kr232");
    CHECK_EQ(project_layer.file,
             std::string("C:/work/app/.krdbg/targets/kr232/overlay.json"));
    CHECK_EQ(project_layer.asset_root, std::string("C:/work/app"));
}
