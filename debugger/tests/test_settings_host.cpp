#include "test_framework.h"

#include "settings_host.h"
#include "settings_json.h"
#include "tool_settings.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "krc/target/target.h"
#include "krdbg/session.h"
#include "krdbg/surface.h"
#include "build_chain.h"
#include "fake_debug_info.h"
#include "fake_target.h"
#include "project_host.h"

namespace {

using namespace krdbg;

std::string environment_value(const char* name) {
#if defined(_WIN32)
    char* value = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&value, &length, name) == 0 && value != nullptr) {
        std::string result(value);
        std::free(value);
        return result;
    }
    return {};
#else
    const char* value = std::getenv(name);
    return value == nullptr ? std::string{} : std::string(value);
#endif
}

class FakeVmProvider final : public ISettingsProvider {
public:
    std::string id() const override { return "vm"; }

    SettingsSchema schema() const override {
        SettingsSchema schema;
        schema.version = 2;
        schema.groups = {
            SettingsGroup{"memory", "Memory", "Guest memory", 10},
        };
        SettingDescriptor ram_setting;
        ram_setting.id = "ram_mb";
        ram_setting.group = "memory";
        ram_setting.label = "RAM";
        ram_setting.description = "Guest RAM.";
        ram_setting.type = SettingType::Int;
        ram_setting.default_json = "128";
        ram_setting.has_range = true;
        ram_setting.min = 16;
        ram_setting.max = 2048;
        ram_setting.step = 16;
        ram_setting.unit = "MiB";
        ram_setting.requires_restart = true;
        schema.settings.push_back(ram_setting);
        SettingDescriptor mode_setting;
        mode_setting.id = "mode";
        mode_setting.group = "memory";
        mode_setting.label = "Mode";
        mode_setting.type = SettingType::Enum;
        mode_setting.default_json = "\"fast\"";
        mode_setting.choices = {"fast", "strict"};
        schema.settings.push_back(mode_setting);
        if (extended) {
            SettingDescriptor extra;
            extra.id = "extended";
            extra.group = "memory";
            extra.label = "Extended";
            extra.type = SettingType::Bool;
            extra.default_json = "false";
            schema.settings.push_back(extra);
        }
        return schema;
    }

    SettingsSnapshot values() const override {
        SettingsSnapshot snapshot;
        snapshot.values["ram_mb"] = ram;
        snapshot.values["mode"] = mode;
        if (extended) {
            snapshot.values["extended"] = extended_value;
        }
        snapshot.origins["ram_mb"] = SettingOrigin::User;
        return snapshot;
    }

    SettingsApplyResult apply(const SettingsSnapshot& next) override {
        SettingsApplyResult result;
        if (reject) {
            result.ok = false;
            result.errors["ram_mb"] = "the VM rejected the change";
            return result;
        }
        if (const auto found = next.values.find("ram_mb");
            found != next.values.end()) {
            const auto* value = std::get_if<std::int64_t>(&found->second);
            if (value == nullptr || *value < 16 || *value > 2048) {
                result.ok = false;
                result.errors["ram_mb"] = "invalid RAM";
                return result;
            }
            ram = *value;
        }
        if (const auto found = next.values.find("mode");
            found != next.values.end()) {
            const auto* value = std::get_if<std::string>(&found->second);
            if (value == nullptr ||
                (*value != "fast" && *value != "strict")) {
                result.ok = false;
                result.errors["mode"] = "invalid mode";
                return result;
            }
            mode = *value;
        }
        if (const auto found = next.values.find("extended");
            found != next.values.end()) {
            if (const auto* value = std::get_if<bool>(&found->second)) {
                extended_value = *value;
            }
        }
        result.reload_required = true;
        return result;
    }

    std::int64_t ram = 128;
    std::string mode = "fast";
    bool extended = false;
    bool extended_value = false;
    bool reject = false;
};

class AggregateHost final : public IHostServices {
public:
    explicit AggregateHost(SettingsAggregator& aggregator)
        : aggregator_(aggregator) {}

    bool choose_and_load(std::string& error) override {
        error = "not available in this test";
        return false;
    }
    bool load_path(const std::string&, std::string& error) override {
        error = "not available in this test";
        return false;
    }
    bool reload(std::string&) override { return true; }
    std::string clipboard_text() override { return {}; }
    void show_error(std::string_view) override {}
    SettingsSchema settings_schema() const override {
        return aggregator_.schema();
    }
    SettingsSnapshot settings_values() const override {
        return aggregator_.values();
    }
    SettingsApplyResult apply_settings(const SettingsSnapshot& values,
                                       SettingsLayer layer) override {
        return aggregator_.apply(values, layer);
    }

private:
    SettingsAggregator& aggregator_;
};

std::unique_ptr<DebugSession> make_session() {
    auto target = std::make_unique<FakeTarget>(true, true);
    return std::make_unique<DebugSession>(
        std::move(target),
        std::optional<DebugInfo>{make_fake_debug_info()},
        std::function<bool(IDebugTarget&, std::string&)>{});
}

// Publishes a schema but no values, so the aggregator has to synthesise each
// canonical default.
class DefaultsOnlyProvider final : public ISettingsProvider {
public:
    std::string id() const override { return "dflt"; }
    SettingsSchema schema() const override {
        SettingsSchema schema;
        schema.groups = {SettingsGroup{"main", "Main", "", 10}};
        SettingDescriptor level;
        level.id = "level";
        level.group = "main";
        level.label = "Level";
        level.type = SettingType::Enum;
        level.default_json = "\"fast\"";
        level.choices = {"fast", "slow"};
        SettingDescriptor count;
        count.id = "count";
        count.group = "main";
        count.label = "Count";
        count.type = SettingType::Int;
        count.default_json = "7";
        count.has_range = true;
        count.min = 0;
        count.max = 100;
        count.step = 1;
        schema.settings = {level, count};
        return schema;
    }
    SettingsSnapshot values() const override { return {}; }
    SettingsApplyResult apply(const SettingsSnapshot& next) override {
        SettingsApplyResult result;
        for (const auto& [id, value] : next.values) {
            stored[id] = value;
        }
        return result;
    }

    std::map<std::string, SettingValue> stored;
};

// Declares a read-only capability but never publishes a value for it: the value
// has to come from the active target's defaults, not from a settings document.
class CapabilityProvider final : public ISettingsProvider {
public:
    std::string id() const override { return "vm"; }
    SettingsSchema schema() const override {
        SettingsSchema schema;
        schema.groups = {SettingsGroup{"device", "Device", "", 10}};
        SettingDescriptor queue;
        queue.id = "console_queue";
        queue.group = "device";
        queue.label = "Console queue";
        queue.type = SettingType::Int;
        queue.default_json = "0";
        queue.read_only = true;
        schema.settings = {queue};
        return schema;
    }
    SettingsSnapshot values() const override { return {}; }
    SettingsApplyResult apply(const SettingsSnapshot& next) override {
        (void)next;
        return {};
    }
};

} // namespace

KRDBG_TEST(settings_aggregator_prefixes_tool_groups_and_settings) {
    FakeVmProvider vm;
    CompilerSettingsProvider cc;
    LinkerSettingsProvider ld;
    AssemblerSettingsProvider assembler;
    DebugSettingsProvider dbg;
    SettingsAggregator aggregator({&vm, &cc, &ld, &assembler, &dbg});

    const SettingsSchema& schema = aggregator.schema();
    CHECK_EQ(schema.version, 2U);
    CHECK_EQ(schema.groups.size(), 6U);
    for (const SettingsGroup& group : schema.groups) {
        CHECK(group.id.rfind("vm.", 0) == 0 || group.id.rfind("cc.", 0) == 0 ||
              group.id.rfind("ld.", 0) == 0 || group.id.rfind("as.", 0) == 0 ||
              group.id.rfind("dbg.", 0) == 0);
    }
    const auto has_setting = [&schema](const std::string& id) {
        for (const SettingDescriptor& setting : schema.settings) {
            if (setting.id == id) {
                return true;
            }
        }
        return false;
    };
    CHECK(has_setting("vm.ram_mb"));
    CHECK(has_setting("cc.target"));
    CHECK(has_setting("cc.optimization"));
    CHECK(has_setting("ld.base"));
    CHECK(has_setting("as.listing"));
    CHECK(has_setting("dbg.source_roots"));
    // A control nothing reads is not a setting: krc always warns and always
    // emits debug info, and has one assembly syntax and no assembler base
    // switch, so none of those may be published.
    CHECK(!has_setting("cc.warnings"));
    CHECK(!has_setting("cc.debug_info"));
    CHECK(!has_setting("ld.strip"));
    CHECK(!has_setting("as.syntax"));
    CHECK(!has_setting("as.base"));
    CHECK(!has_setting("vm.target"));

    const SettingsSnapshot& values = aggregator.values();
    CHECK(std::holds_alternative<std::int64_t>(
        values.values.at("vm.ram_mb")));
    CHECK_EQ(std::get<std::string>(values.values.at("cc.target")),
             std::string("kr32"));
    // A provider's current value is not an origin: without a layer naming it,
    // every value is a code default.
    CHECK_EQ(values.origins.at("vm.ram_mb"), SettingOrigin::Default);
}

KRDBG_TEST(settings_aggregator_applies_valid_changes_and_reloads) {
    FakeVmProvider vm;
    CompilerSettingsProvider cc;
    LinkerSettingsProvider ld;
    AssemblerSettingsProvider assembler;
    DebugSettingsProvider dbg;
    SettingsAggregator aggregator({&vm, &cc, &ld, &assembler, &dbg});

    SettingsSnapshot next = aggregator.values();
    next.values["vm.ram_mb"] = std::int64_t{256};
    next.values["cc.optimization"] = std::string("-O1");
    next.values["ld.map"] = true;
    const SettingsApplyResult result =
        aggregator.apply(next, SettingsLayer::Project);
    CHECK(result.ok);
    CHECK(result.reload_required);
    CHECK_EQ(vm.ram, 256);
    CHECK_EQ(cc.settings().optimization, std::string("-O1"));
    CHECK(ld.settings().map);
    CHECK_EQ(std::get<std::int64_t>(
                 aggregator.values().values.at("vm.ram_mb")),
             256);
}

KRDBG_TEST(settings_aggregator_rejects_invalid_values_transactionally) {
    FakeVmProvider vm;
    CompilerSettingsProvider cc;
    LinkerSettingsProvider ld;
    AssemblerSettingsProvider assembler;
    DebugSettingsProvider dbg;
    SettingsAggregator aggregator({&vm, &cc, &ld, &assembler, &dbg});

    SettingsSnapshot next = aggregator.values();
    next.values["vm.ram_mb"] = std::int64_t{4};
    next.values["cc.optimization"] = std::string("bogus");
    const SettingsApplyResult result =
        aggregator.apply(next, SettingsLayer::User);
    CHECK(!result.ok);
    CHECK(result.errors.count("vm.ram_mb") == 1U);
    CHECK(result.errors.count("cc.optimization") == 1U);
    CHECK_EQ(vm.ram, 128);
    CHECK_EQ(cc.settings().optimization, std::string("-O2"));

    vm.reject = true;
    SettingsSnapshot rejected = aggregator.values();
    rejected.values["vm.ram_mb"] = std::int64_t{256};
    rejected.values["cc.optimization"] = std::string("-O1");
    const SettingsApplyResult rejected_result =
        aggregator.apply(rejected, SettingsLayer::Project);
    CHECK(!rejected_result.ok);
    CHECK_EQ(vm.ram, 128);
    CHECK_EQ(cc.settings().optimization, std::string("-O2"));
}

KRDBG_TEST(settings_aggregator_refreshes_the_schema_after_load) {
    FakeVmProvider vm;
    CompilerSettingsProvider cc;
    SettingsAggregator aggregator({&vm, &cc});
    CHECK_EQ(aggregator.schema().settings.size(), 6U);
    vm.extended = true;
    std::string error;
    CHECK(aggregator.refresh(error));
    CHECK(error.empty());
    bool found = false;
    for (const SettingDescriptor& setting : aggregator.schema().settings) {
        found = found || setting.id == "vm.extended";
    }
    CHECK(found);
}

KRDBG_TEST(settings_aggregator_json_round_trips) {
    FakeVmProvider vm;
    CompilerSettingsProvider cc;
    DebugSettingsProvider dbg;
    SettingsAggregator aggregator({&vm, &cc, &dbg});
    const std::string schema_json =
        settings_json::schema_to_json(aggregator.schema());
    SettingsSchema parsed;
    std::string error;
    CHECK(settings_json::schema_from_json(schema_json, parsed, error));
    bool found = false;
    for (const SettingDescriptor& setting : parsed.settings) {
        found = found || setting.id == "cc.optimization";
    }
    CHECK(found);
    const std::string values_json =
        settings_json::snapshot_to_json(aggregator.schema(), aggregator.values());
    SettingsSnapshot values;
    CHECK(settings_json::snapshot_from_json(values_json, aggregator.schema(),
                                            values, error));
    CHECK_EQ(std::get<std::string>(values.values.at("cc.target")),
             std::string("kr32"));
}

KRDBG_TEST(settings_tool_fields_render_in_the_existing_dialog) {
    FakeVmProvider vm;
    CompilerSettingsProvider cc;
    LinkerSettingsProvider ld;
    AssemblerSettingsProvider assembler;
    DebugSettingsProvider dbg;
    SettingsAggregator aggregator({&vm, &cc, &ld, &assembler, &dbg});
    AggregateHost host(aggregator);
    std::unique_ptr<DebugSession> session = make_session();
    DebuggerSurface surface(*session, host);
    surface.resize(1440, 900);
    surface.set_program_info(
        ProgramInfo{"examples/fake/main.c", "fake.kr32", 0x1000, true});
    const Rect gear = surface.layout().toolbar_gear;
    platform::Event open;
    open.kind = platform::Event::Kind::MouseDown;
    open.x = gear.x + gear.width / 2;
    open.y = gear.y + gear.height / 2;
    surface.handle_event(open);
    const Rect dialog = surface.layout().settings_dialog;
    platform::Event select_cc;
    select_cc.kind = platform::Event::Kind::MouseDown;
    select_cc.x = dialog.x + 20;
    select_cc.y = dialog.y + 40 + 22 + 8;
    surface.handle_event(select_cc);
    Canvas canvas(surface.width(), surface.height());
    surface.render(canvas);
    char hash[24] = {};
    std::snprintf(hash, sizeof(hash), "%016llX",
                  static_cast<unsigned long long>(canvas.hash()));
#if defined(__linux__)
    const std::string path =
        std::string(KRDBG_GOLDEN_DIR) + "/tool-settings-linux.hash";
#else
    const std::string path =
        std::string(KRDBG_GOLDEN_DIR) + "/tool-settings.hash";
#endif
    if (krdbg::test::update_goldens()) {
        krdbg::test::write_golden(path, std::string(hash));
        return;
    }
    std::ifstream input(path);
    std::string expected;
    std::getline(input, expected);
    CHECK_EQ(std::string(hash), expected);
}

KRDBG_TEST(settings_aggregator_synthesises_descriptor_defaults) {
    DefaultsOnlyProvider provider;
    SettingsAggregator aggregator({&provider});
    const SettingsSnapshot& values = aggregator.values();
    CHECK_EQ(values.values.size(), 2U);
    CHECK_EQ(std::get<std::string>(values.values.at("dflt.level")),
             std::string("fast"));
    CHECK_EQ(std::get<std::int64_t>(values.values.at("dflt.count")), 7);
    CHECK(values.origins.at("dflt.level") == SettingOrigin::Default);
    CHECK(values.origins.at("dflt.count") == SettingOrigin::Default);
}

KRDBG_TEST(settings_aggregator_resolves_per_target_optimization_defaults) {
    CompilerSettingsProvider cc;
    SettingsAggregator aggregator({&cc});
    // The table itself is the contract: explicit values with provenance.
    const auto kr232 = target_defaults("kr232");
    CHECK(!kr232.empty());
    bool optimization_found = false;
    bool capability_found = false;
    for (const TargetDefaultValue& row : kr232) {
        CHECK(!row.provenance.empty());
        optimization_found = optimization_found ||
                             (row.setting_id == "cc.optimization" &&
                              row.kind == TargetDefaultClass::Setting);
        capability_found = capability_found ||
                           row.kind == TargetDefaultClass::Capability;
    }
    CHECK(optimization_found);
    CHECK(capability_found);

    const auto expect_optimization = [&aggregator](const std::string& target,
                                                   const std::string& level) {
        aggregator.set_active_target(target);
        const SettingsApplyResult result =
            aggregator.apply_layer_documents(nullptr, nullptr);
        CHECK(result.ok);
        CHECK_EQ(std::get<std::string>(
                     aggregator.values().values.at("cc.optimization")),
                 level);
        CHECK_EQ(aggregator.active_target(), target);
    };
    expect_optimization("kr232", "-O2");
    expect_optimization("kr32", "-O2");
    expect_optimization("kr16", "-O2");
    expect_optimization("kr216", "-O2");
    // A target with no defaults row keeps the descriptor default.
    expect_optimization("kr64", "-O2");
}

KRDBG_TEST(settings_layer_documents_resolve_in_precedence_order) {
    FakeVmProvider vm;
    CompilerSettingsProvider cc;
    SettingsAggregator aggregator({&vm, &cc});
    aggregator.set_active_target("kr232");

    SettingsDocument user;
    user.shared.values["vm.ram_mb"] = std::int64_t{1024};
    user.shared.origins["vm.ram_mb"] = SettingOrigin::User;
    user.targets["kr232"].values["vm.ram_mb"] = std::int64_t{512};
    user.targets["kr232"].origins["vm.ram_mb"] = SettingOrigin::User;
    user.targets["kr232"].values["cc.optimization"] = std::string("-O0");
    user.targets["kr232"].origins["cc.optimization"] = SettingOrigin::User;

    SettingsDocument project;
    project.shared.values["vm.ram_mb"] = std::int64_t{256};
    project.shared.origins["vm.ram_mb"] = SettingOrigin::Project;
    project.targets["kr232"].values["vm.ram_mb"] = std::int64_t{2048};
    project.targets["kr232"].origins["vm.ram_mb"] = SettingOrigin::Project;

    SettingsApplyResult result =
        aggregator.apply_layer_documents(&user, &project);
    CHECK(result.ok);
    CHECK_EQ(std::get<std::int64_t>(
                 aggregator.values().values.at("vm.ram_mb")),
             2048);
    CHECK_EQ(aggregator.values().origins.at("vm.ram_mb"),
             SettingOrigin::Project);
    // The user target section beats the kr232 target default.
    CHECK_EQ(std::get<std::string>(
                 aggregator.values().values.at("cc.optimization")),
             std::string("-O0"));
    CHECK_EQ(aggregator.values().origins.at("cc.optimization"),
             SettingOrigin::User);

    project.targets.clear();
    result = aggregator.apply_layer_documents(&user, &project);
    CHECK(result.ok);
    CHECK_EQ(std::get<std::int64_t>(
                 aggregator.values().values.at("vm.ram_mb")),
             256);
    CHECK_EQ(aggregator.values().origins.at("vm.ram_mb"),
             SettingOrigin::Project);

    project = {};
    result = aggregator.apply_layer_documents(&user, &project);
    CHECK(result.ok);
    CHECK_EQ(std::get<std::int64_t>(
                 aggregator.values().values.at("vm.ram_mb")),
             512);
    CHECK_EQ(aggregator.values().origins.at("vm.ram_mb"),
             SettingOrigin::User);

    result = aggregator.apply_layer_documents(nullptr, nullptr);
    CHECK(result.ok);
    // kr232's capability row reports 256 MiB of fixed guest RAM.
    CHECK_EQ(std::get<std::int64_t>(
                 aggregator.values().values.at("vm.ram_mb")),
             256);
    CHECK(aggregator.values().origins.at("vm.ram_mb") ==
          SettingOrigin::Default);
    CHECK_EQ(std::get<std::string>(
                 aggregator.values().values.at("cc.optimization")),
             std::string("-O2"));
}

KRDBG_TEST(settings_layer_documents_apply_only_the_active_target_section) {
    FakeVmProvider vm;
    CompilerSettingsProvider cc;
    SettingsAggregator aggregator({&vm, &cc});
    SettingsDocument user;
    user.targets["kr232"].values["vm.ram_mb"] = std::int64_t{512};
    user.targets["kr232"].origins["vm.ram_mb"] = SettingOrigin::User;

    aggregator.set_active_target("kr32");
    CHECK(aggregator.apply_layer_documents(&user, nullptr).ok);
    // kr232's section is invisible: kr32 sees the descriptor default.
    CHECK_EQ(std::get<std::int64_t>(
                 aggregator.values().values.at("vm.ram_mb")),
             128);

    aggregator.set_active_target("kr232");
    CHECK(aggregator.apply_layer_documents(&user, nullptr).ok);
    CHECK_EQ(std::get<std::int64_t>(
                 aggregator.values().values.at("vm.ram_mb")),
             512);
}

KRDBG_TEST(settings_layer_documents_reject_invalid_values_transactionally) {
    FakeVmProvider vm;
    SettingsAggregator aggregator({&vm});
    aggregator.set_active_target("kr232");
    SettingsDocument project;
    project.targets["kr232"].values["vm.ram_mb"] = std::int64_t{4};
    project.targets["kr232"].origins["vm.ram_mb"] = SettingOrigin::Project;
    const SettingsApplyResult result =
        aggregator.apply_layer_documents(nullptr, &project);
    CHECK(!result.ok);
    CHECK(result.errors.count("vm.ram_mb") == 1U);
    CHECK_EQ(vm.ram, 128);
    CHECK_EQ(std::get<std::int64_t>(
                 aggregator.values().values.at("vm.ram_mb")),
             128);
}

KRDBG_TEST(settings_read_only_capabilities_come_from_target_defaults) {
    CapabilityProvider provider;
    SettingsAggregator aggregator({&provider});
    aggregator.set_active_target("kr232");
    SettingsDocument project;
    // A document cannot override a fixed capability.
    project.targets["kr232"].values["vm.console_queue"] = std::int64_t{99};
    project.targets["kr232"].origins["vm.console_queue"] = SettingOrigin::Project;
    CHECK(aggregator.apply_layer_documents(nullptr, &project).ok);
    const auto queue = aggregator.values().values.at("vm.console_queue");
    const auto* queue_number = std::get_if<std::int64_t>(&queue);
    CHECK(queue_number != nullptr);
    CHECK_EQ(queue.index(), 1U);
    CHECK_EQ(queue_number != nullptr ? *queue_number : -1, 16);
    CHECK(aggregator.values().origins.at("vm.console_queue") ==
          SettingOrigin::Default);

    // And the target defaults table carries the read-only device contract for
    // each audited target. The typed readers avoid throwing on a wrong variant so
    // a mismatch shows up as a CHECK failure.
    const auto target_int = [](const std::string& target,
                               const std::string& id) -> std::int64_t {
        const std::optional<SettingValue> value = target_default(target, id);
        if (!value.has_value()) {
            return -1;
        }
        const auto* number = std::get_if<std::int64_t>(&*value);
        return number != nullptr ? *number : -1;
    };
    const auto target_bool = [](const std::string& target,
                                const std::string& id) -> int {
        const std::optional<SettingValue> value = target_default(target, id);
        if (!value.has_value()) {
            return -1;
        }
        const auto* flag = std::get_if<bool>(&*value);
        return flag == nullptr ? -1 : (*flag ? 1 : 0);
    };
    CHECK_EQ(target_int("kr32", "vm.keyboard_fifo"), 64);
    CHECK_EQ(target_int("kr232", "vm.console_queue"), 16);
    CHECK_EQ(target_bool("kr232", "vm.has_video"), 1);
    CHECK_EQ(target_int("kr32", "vm.pointer_bits"), 32);
    CHECK_EQ(target_int("kr216", "vm.memory_kb"), 64);
    // kr16 is out of scope: it has no defaults rows and no selector choice.
    CHECK(target_defaults("kr16").empty());
}

KRDBG_TEST(settings_gc_sections_defaults_on_for_kr216_and_kr232_with_opt_out) {
    LinkerSettingsProvider ld;
    SettingsAggregator aggregator({&ld});
    const auto effective = [&aggregator](const std::string& target,
                                         const SettingsDocument* user) {
        aggregator.set_active_target(target);
        CHECK(aggregator.apply_layer_documents(user, nullptr).ok);
        const auto& values = aggregator.values().values;
        const auto found = values.find("ld.gc_sections");
        if (found == values.end()) {
            return -1;
        }
        const auto* flag = std::get_if<bool>(&found->second);
        return flag == nullptr ? -1 : (*flag ? 1 : 0);
    };
    CHECK_EQ(effective("kr216", nullptr), 1);
    CHECK_EQ(effective("kr32", nullptr), 0);
    CHECK_EQ(effective("kr232", nullptr), 1);
    // The user's false is the explicit opt-out for the active target.
    SettingsDocument user;
    user.targets["kr216"].values["ld.gc_sections"] = false;
    user.targets["kr216"].origins["ld.gc_sections"] = SettingOrigin::User;
    CHECK_EQ(effective("kr216", &user), 0);
    SettingsDocument kr232_user;
    kr232_user.targets["kr232"].values["ld.gc_sections"] = false;
    kr232_user.targets["kr232"].origins["ld.gc_sections"] = SettingOrigin::User;
    CHECK_EQ(effective("kr232", &kr232_user), 0);
    // The table itself carries the row for both opt-out targets, with provenance.
    for (const char* target : {"kr216", "kr232"}) {
        const std::optional<SettingValue> row =
            target_default(target, "ld.gc_sections");
        CHECK(row.has_value());
        if (row.has_value()) {
            const auto* flag = std::get_if<bool>(&*row);
            CHECK(flag != nullptr);
            if (flag != nullptr) {
                CHECK(*flag);
            }
        }
    }
}

KRDBG_TEST(settings_presentation_preferences_are_shared) {
    PresentationSettingsProvider presentation;
    SettingsAggregator aggregator({&presentation});
    const SettingsSchema& schema = aggregator.schema();
    for (const SettingDescriptor& descriptor : schema.settings) {
        CHECK(descriptor.scope == SettingScope::Shared);
    }
    // Both font scales are in the one Presentation group the dialog shows; they
    // are separate rows with separate defaults and the same accepted range.
    const auto descriptor = [&schema](const std::string& id)
        -> const SettingDescriptor* {
        for (const SettingDescriptor& candidate : schema.settings) {
            if (candidate.id == id) {
                return &candidate;
            }
        }
        return nullptr;
    };
    const SettingDescriptor* font = descriptor("ui.font_scale");
    const SettingDescriptor* display = descriptor("ui.display_font_scale");
    const SettingDescriptor* auto_continue = descriptor("ui.auto_continue");
    CHECK(font != nullptr);
    CHECK(display != nullptr);
    CHECK(auto_continue != nullptr);
    if (font != nullptr && display != nullptr) {
        // The aggregator prefixes every provider id with the provider id.
        CHECK_EQ(font->group, std::string("ui.presentation"));
        CHECK_EQ(display->group, std::string("ui.presentation"));
        CHECK(font->type == SettingType::Int);
        CHECK(display->type == SettingType::Int);
        CHECK(font->has_range);
        CHECK(display->has_range);
        CHECK_EQ(font->min, 50.0);
        CHECK_EQ(font->max, 200.0);
        CHECK_EQ(display->min, 50.0);
        CHECK_EQ(display->max, 200.0);
        CHECK_EQ(font->default_json, std::string("100"));
        CHECK_EQ(display->default_json, std::string("130"));
        CHECK(!font->requires_restart);
        CHECK(!display->requires_restart);
    }
    if (auto_continue != nullptr) {
        CHECK_EQ(auto_continue->group, std::string("ui.presentation"));
        CHECK(auto_continue->type == SettingType::Bool);
        CHECK_EQ(auto_continue->default_json, std::string("true"));
        CHECK(!auto_continue->requires_restart);
    }
    // Every key is synthesised from its canonical default: the current built-in
    // behaviour, not an empty placeholder.
    const SettingsSnapshot& defaults = aggregator.values();
    CHECK_EQ(std::get<std::int64_t>(
                 defaults.values.at("ui.com_scrollback")),
             5000);
    CHECK_EQ(std::get<std::int64_t>(defaults.values.at("ui.com_input_cap")),
             4096);
    CHECK_EQ(std::get<std::int64_t>(defaults.values.at("ui.video_popout_width")),
             640);
    CHECK_EQ(std::get<std::int64_t>(defaults.values.at("ui.video_popout_height")),
             480);
    CHECK_EQ(std::get<std::string>(defaults.values.at("ui.video_fit")),
             std::string("fit"));
    CHECK_EQ(std::get<std::int64_t>(defaults.values.at("ui.font_scale")), 100);
    CHECK_EQ(std::get<std::int64_t>(defaults.values.at("ui.display_font_scale")),
             130);
    CHECK_EQ(std::get<bool>(defaults.values.at("ui.auto_continue")), true);
    CHECK_EQ(presentation.settings().font_scale, 100);
    CHECK_EQ(presentation.settings().display_font_scale, 130);
    CHECK(presentation.settings().auto_continue);

    SettingsSnapshot next = aggregator.values();
    next.values["ui.com_scrollback"] = std::int64_t{2000};
    next.origins["ui.com_scrollback"] = SettingOrigin::User;
    // The two scales move independently: a UI change must not touch the display
    // value and a display change must not touch the UI value.
    next.values["ui.font_scale"] = std::int64_t{120};
    next.origins["ui.font_scale"] = SettingOrigin::User;
    next.values["ui.display_font_scale"] = std::int64_t{170};
    next.origins["ui.display_font_scale"] = SettingOrigin::User;
    CHECK(aggregator.apply(next, SettingsLayer::User).ok);
    CHECK_EQ(presentation.settings().com_scrollback, 2000);
    CHECK_EQ(presentation.settings().font_scale, 120);
    CHECK_EQ(presentation.settings().display_font_scale, 170);
    CHECK_EQ(aggregator.values().origins.at("ui.com_scrollback"),
             SettingOrigin::User);
    // Automatic Continue is on by default and can be turned off as a shared
    // user setting; the value round-trips through the aggregator.
    SettingsSnapshot disabled = aggregator.values();
    disabled.values["ui.auto_continue"] = false;
    disabled.origins["ui.auto_continue"] = SettingOrigin::User;
    CHECK(aggregator.apply(disabled, SettingsLayer::User).ok);
    CHECK(!presentation.settings().auto_continue);
    CHECK_EQ(std::get<bool>(aggregator.values().values.at("ui.auto_continue")),
             false);

    // Each scale is validated by its own row's range: out-of-range or off-step
    // values are rejected and leave the previous values in place.
    SettingsSnapshot invalid = aggregator.values();
    invalid.values["ui.font_scale"] = std::int64_t{300};
    CHECK(!aggregator.apply(invalid, SettingsLayer::User).ok);
    invalid = aggregator.values();
    invalid.values["ui.display_font_scale"] = std::int64_t{10};
    CHECK(!aggregator.apply(invalid, SettingsLayer::User).ok);
    invalid = aggregator.values();
    invalid.values["ui.display_font_scale"] = std::int64_t{133};
    CHECK(!aggregator.apply(invalid, SettingsLayer::User).ok);
    CHECK_EQ(presentation.settings().font_scale, 120);
    CHECK_EQ(presentation.settings().display_font_scale, 170);
}

// An explicit `ui.font_scale` stored by an older host was 115% because that was
// the old default. The new default is 100%, but a stored value is a user choice,
// not a default: it must keep its meaning, and the new display scale appears
// beside it from its own descriptor default.
KRDBG_TEST(settings_old_stored_font_scale_keeps_its_value) {
    PresentationSettingsProvider presentation;
    SettingsAggregator aggregator({&presentation});
    SettingsDocument user;
    user.shared.values["ui.font_scale"] = std::int64_t{115};
    user.shared.origins["ui.font_scale"] = SettingOrigin::User;
    CHECK(aggregator.apply_layer_documents(&user, nullptr).ok);
    CHECK_EQ(std::get<std::int64_t>(
                 aggregator.values().values.at("ui.font_scale")),
             115);
    CHECK_EQ(aggregator.values().origins.at("ui.font_scale"),
             SettingOrigin::User);
    CHECK_EQ(presentation.settings().font_scale, 115);
    // Nothing stored for the new scale: its default is used and reported as a
    // default, not inherited from the UI scale.
    CHECK_EQ(std::get<std::int64_t>(
                 aggregator.values().values.at("ui.display_font_scale")),
             130);
    CHECK_EQ(aggregator.values().origins.at("ui.display_font_scale"),
             SettingOrigin::Default);
    CHECK_EQ(presentation.settings().display_font_scale, 130);

    // A stored value equal to today's default is still a stored user value: the
    // sparse-document rule only stops the host from *writing* defaults, it does
    // not discard an explicit one on load.
    SettingsDocument explicit_default;
    explicit_default.shared.values["ui.font_scale"] = std::int64_t{100};
    explicit_default.shared.origins["ui.font_scale"] = SettingOrigin::User;
    CHECK(aggregator.apply_layer_documents(&explicit_default, nullptr).ok);
    CHECK_EQ(aggregator.values().origins.at("ui.font_scale"),
             SettingOrigin::User);
    CHECK_EQ(std::get<std::int64_t>(
                 aggregator.values().values.at("ui.font_scale")),
             100);
}

KRDBG_TEST(settings_optimization_choice_includes_o2) {
    CompilerSettingsProvider cc;
    SettingsAggregator aggregator({&cc});
    const auto found = std::find_if(
        aggregator.schema().settings.begin(),
        aggregator.schema().settings.end(),
        [](const SettingDescriptor& descriptor) {
            return descriptor.id == "cc.optimization";
        });
    CHECK(found != aggregator.schema().settings.end());
    CHECK(std::find(found->choices.begin(), found->choices.end(), "-O2") !=
          found->choices.end());
}

KRDBG_TEST(settings_apply_clears_an_absent_field_back_to_its_default) {
    FakeVmProvider vm;
    SettingsAggregator aggregator({&vm});
    SettingsSnapshot next = aggregator.values();
    next.values["vm.ram_mb"] = std::int64_t{256};
    next.origins["vm.ram_mb"] = SettingOrigin::User;
    CHECK(aggregator.apply(next, SettingsLayer::User).ok);
    CHECK_EQ(vm.ram, 256);
    CHECK_EQ(aggregator.values().origins.at("vm.ram_mb"),
             SettingOrigin::User);

    // The dialog sends the whole snapshot; a cleared field is absent from it.
    SettingsSnapshot cleared = aggregator.values();
    cleared.values.erase("vm.ram_mb");
    cleared.origins.erase("vm.ram_mb");
    CHECK(aggregator.apply(cleared, SettingsLayer::User).ok);
    CHECK_EQ(vm.ram, 128);
    CHECK_EQ(std::get<std::int64_t>(
                 aggregator.values().values.at("vm.ram_mb")),
             128);
    CHECK(aggregator.values().origins.at("vm.ram_mb") ==
          SettingOrigin::Default);
}

KRDBG_TEST(build_chain_rejects_an_unknown_optimization_level) {
    host::BuildChain chain(host::ToolchainPaths{});
    host::BuildOptions options;
    options.target = "kr32";
    options.optimization = "-O3";
    const host::BuildResult result = chain.build("example.c", options);
    CHECK(!result.ok);
    CHECK(result.error.find("optimization") != std::string::npos);
}

// --- The one build-target selection --------------------------------------

KRDBG_TEST(settings_target_choices_are_the_buildable_targets) {
    CompilerSettingsProvider cc;
    LinkerSettingsProvider ld;
    AssemblerSettingsProvider assembler;
    DebugSettingsProvider dbg;
    SettingsAggregator aggregator({&cc, &ld, &assembler, &dbg});
    const auto target = std::find_if(
        aggregator.schema().settings.begin(), aggregator.schema().settings.end(),
        [](const SettingDescriptor& descriptor) {
            return descriptor.id == "cc.target";
        });
    CHECK(target != aggregator.schema().settings.end());
    if (target == aggregator.schema().settings.end()) {
        return;
    }
    CHECK(target->type == SettingType::Enum);
    CHECK(target->scope == SettingScope::Shared);
    CHECK(target->requires_restart);
    CHECK_EQ(target->choices.size(), 3U);
    CHECK(std::find(target->choices.begin(), target->choices.end(), "kr32") !=
          target->choices.end());
    CHECK(std::find(target->choices.begin(), target->choices.end(), "kr216") !=
          target->choices.end());
    CHECK(std::find(target->choices.begin(), target->choices.end(), "kr232") !=
          target->choices.end());
    CHECK(std::find(target->choices.begin(), target->choices.end(), "kr16") ==
          target->choices.end());
    CHECK(std::find(target->choices.begin(), target->choices.end(), "kr64") ==
          target->choices.end());
    CHECK_EQ(supported_targets().size(), 3U);
    CHECK(is_supported_target("kr32"));
    CHECK(is_supported_target("kr216"));
    CHECK(is_supported_target("kr232"));
    CHECK(!is_supported_target("kr16"));
    CHECK(!is_supported_target("kr64"));
    // One selector: no other per-tool provider publishes a target concept.
    for (const SettingDescriptor& descriptor : aggregator.schema().settings) {
        CHECK(descriptor.id == "cc.target" ||
              descriptor.id.find(".target") == std::string::npos);
    }
    // The host's "buildable" list is the compiler's runnable profiles. A new
    // backend fails this row rather than appearing in the dialog without a load
    // path.
    for (const krc::target::TargetProfile& profile :
         krc::target::target_profiles()) {
        const bool runnable = profile.backend_available &&
                              profile.id != krc::target::TargetId::Kr64;
        CHECK_EQ(is_supported_target(profile.name), runnable);
    }
}

KRDBG_TEST(settings_clean_profile_defaults_every_field_to_the_loaded_target) {
    CompilerSettingsProvider cc;
    LinkerSettingsProvider ld;
    AssemblerSettingsProvider assembler;
    DebugSettingsProvider dbg;
    SettingsAggregator aggregator({&cc, &ld, &assembler, &dbg});
    // No user and no project document: every value comes from the code and the
    // target defaults, so every badge is D and the target row names the machine
    // whose defaults are in force.
    for (const std::string& target : supported_targets()) {
        aggregator.set_active_target(target);
        const SettingsApplyResult result =
            aggregator.apply_layer_documents(nullptr, nullptr);
        CHECK(result.ok);
        for (const SettingDescriptor& descriptor :
             aggregator.schema().settings) {
            CHECK(aggregator.values().origins.at(descriptor.id) ==
                  SettingOrigin::Default);
        }
        CHECK_EQ(std::get<std::string>(
                     aggregator.values().values.at("cc.target")),
                 target);
    }
}

KRDBG_TEST(settings_retired_vm_target_migrates_to_cc_target) {
    CompilerSettingsProvider cc;
    SettingsAggregator aggregator({&cc});
    const SettingsSchema tolerant = legacy_document_schema(aggregator.schema());
    SettingsDocument document;
    std::string error;
    CHECK(settings_json::document_from_json(
        R"({"version":2,"shared":{"values":{"vm.target":"kr216"},)"
        R"("origins":{"vm.target":"user"}},"targets":{}})",
        tolerant, document, error));
    // The retired duplicate parses only against the tolerant schema; the live
    // schema does not publish it, so the dialog can never show it.
    CHECK_EQ(document.shared.values.count("vm.target"), 1U);
    bool live_schema_has_it = false;
    for (const SettingDescriptor& descriptor : aggregator.schema().settings) {
        live_schema_has_it = live_schema_has_it || descriptor.id == "vm.target";
    }
    CHECK(!live_schema_has_it);

    const std::vector<std::string> notes = normalize_target_selection(document);
    CHECK_EQ(notes.size(), 1U);
    CHECK(notes.front().find("migrated retired 'vm.target'") !=
          std::string::npos);
    CHECK_EQ(document.shared.values.count("vm.target"), 0U);
    CHECK_EQ(std::get<std::string>(document.shared.values.at("cc.target")),
             std::string("kr216"));

    const SettingsApplyResult applied =
        aggregator.apply_layer_documents(&document, nullptr);
    CHECK(applied.ok);
    CHECK_EQ(std::get<std::string>(
                 aggregator.values().values.at("cc.target")),
             std::string("kr216"));
    CHECK_EQ(aggregator.values().origins.at("cc.target"), SettingOrigin::User);
}

KRDBG_TEST(settings_stale_target_value_is_rejected_with_a_diagnostic) {
    CompilerSettingsProvider cc;
    SettingsAggregator aggregator({&cc});
    aggregator.set_active_target("kr32");
    const SettingsSchema tolerant = legacy_document_schema(aggregator.schema());
    SettingsDocument document;
    std::string error;
    CHECK(settings_json::document_from_json(
        R"({"version":2,"shared":{"values":{"cc.target":"kr16"},)"
        R"("origins":{"cc.target":"user"}},)"
        R"("targets":{"kr16":{"values":{"cc.target":"kr16"}}}})",
        tolerant, document, error));
    const std::vector<std::string> notes = normalize_target_selection(document);
    bool stale_named = false;
    for (const std::string& note : notes) {
        stale_named = stale_named ||
                      note.find("stale build target 'kr16'") != std::string::npos;
    }
    CHECK(stale_named);
    CHECK_EQ(document.shared.values.count("cc.target"), 0U);
    // A copy in a target section - including the dead kr16 section - is not a
    // selection either.
    CHECK_EQ(document.targets.at("kr16").values.count("cc.target"), 0U);

    const SettingsApplyResult applied =
        aggregator.apply_layer_documents(&document, nullptr);
    CHECK(applied.ok);
    // The stale value is not shown as a user selection: the clean default for
    // the active target applies.
    CHECK_EQ(std::get<std::string>(
                 aggregator.values().values.at("cc.target")),
             std::string("kr32"));
    CHECK_EQ(aggregator.values().origins.at("cc.target"), SettingOrigin::Default);
}

KRDBG_TEST(settings_authoritative_target_overrides_a_persisted_selection) {
    CompilerSettingsProvider cc;
    SettingsAggregator aggregator({&cc});
    SettingsDocument document;
    document.shared.values["cc.target"] = std::string("kr216");
    document.shared.origins["cc.target"] = SettingOrigin::User;
    const std::vector<std::string> notes =
        normalize_target_selection(document, "kr232");
    CHECK_EQ(notes.size(), 1U);
    CHECK(notes.front().find("kr232") != std::string::npos);
    CHECK(notes.front().find("authoritative") != std::string::npos);
    CHECK_EQ(document.shared.values.count("cc.target"), 0U);

    aggregator.set_active_target("kr232");
    const SettingsApplyResult applied =
        aggregator.apply_layer_documents(&document, nullptr);
    CHECK(applied.ok);
    // With the persisted value gone, the loaded image's target is the default.
    CHECK_EQ(std::get<std::string>(
                 aggregator.values().values.at("cc.target")),
             std::string("kr232"));
    CHECK_EQ(aggregator.values().origins.at("cc.target"), SettingOrigin::Default);
}

KRDBG_TEST(settings_target_selection_persists_and_set_rejects_a_stale_value) {
    CompilerSettingsProvider cc;
    SettingsAggregator aggregator({&cc});
    // `--set cc.target=...` is a typed snapshot with an explicit User origin.
    SettingsSnapshot snapshot = aggregator.values();
    snapshot.values["cc.target"] = std::string("kr216");
    snapshot.origins["cc.target"] = SettingOrigin::User;
    CHECK(aggregator.apply(snapshot, SettingsLayer::User).ok);
    CHECK_EQ(cc.settings().target, std::string("kr216"));
    CHECK_EQ(aggregator.values().origins.at("cc.target"), SettingOrigin::User);

    // A stale value is rejected transactionally, naming the choices, and the
    // provider keeps the last accepted value.
    SettingsSnapshot stale = aggregator.values();
    stale.values["cc.target"] = std::string("kr16");
    stale.origins["cc.target"] = SettingOrigin::User;
    const SettingsApplyResult rejected =
        aggregator.apply(stale, SettingsLayer::User);
    CHECK(!rejected.ok);
    CHECK_EQ(rejected.errors.count("cc.target"), 1U);
    if (rejected.errors.count("cc.target") != 0U) {
        CHECK(rejected.errors.at("cc.target").find("kr216") !=
              std::string::npos);
    }
    CHECK_EQ(cc.settings().target, std::string("kr216"));

    // The shared document round-trips the selection and never carries the
    // retired duplicate.
    const std::filesystem::path work =
        std::filesystem::current_path() / "build" / "krdbg-target-persist";
    std::filesystem::remove_all(work);
    std::filesystem::create_directories(work);
    const std::filesystem::path path = work / "settings.json";
    SettingsDocument document;
    document.shared.values["cc.target"] = std::string("kr232");
    document.shared.origins["cc.target"] = SettingOrigin::User;
    std::string error;
    CHECK(settings_json::save_document_file(path.string(),
                                            aggregator.schema(), document,
                                            error));
    SettingsDocument reloaded;
    CHECK(settings_json::load_document_file(
        path.string(), legacy_document_schema(aggregator.schema()), reloaded,
        error));
    CHECK_EQ(std::get<std::string>(reloaded.shared.values.at("cc.target")),
             std::string("kr232"));
    CHECK_EQ(reloaded.shared.values.count("vm.target"), 0U);
    CHECK_EQ(normalize_target_selection(reloaded).size(), 0U);
    std::filesystem::remove_all(work);
}

// --- The settings file location ------------------------------------------

namespace {

using SettingsLocation = krdbg::settings_json::SettingsLocation;
using SettingsPathCandidate = krdbg::settings_json::SettingsPathCandidate;
using SettingsPathInputs = krdbg::settings_json::SettingsPathInputs;
using SettingsPathOrigin = krdbg::settings_json::SettingsPathOrigin;

std::string forward_slashes(std::string text) {
    for (char& ch : text) {
        if (ch == '\\') {
            ch = '/';
        }
    }
    return text;
}

std::string settings_path_root(const char* name) {
    return (std::filesystem::current_path() / "build" / name).string();
}

// The platform environment bases a resolver run injects, under a scratch root.
SettingsPathInputs settings_path_inputs_for(const std::string& root) {
    SettingsPathInputs inputs;
#if defined(_WIN32)
    inputs.app_data = root + "/appdata";
    inputs.local_app_data = root + "/localappdata";
#else
    inputs.app_data = root + "/config";
    inputs.local_app_data = root + "/state";
#endif
    inputs.home = root + "/home";
    return inputs;
}

void write_settings_file(const std::string& path) {
    const std::filesystem::path file(path);
    if (file.has_parent_path()) {
        std::filesystem::create_directories(file.parent_path());
    }
    std::ofstream output(file);
    output << "{\"version\":2,\"shared\":{},\"targets\":{}}\n";
}

} // namespace

KRDBG_TEST(settings_path_override_beats_environment_and_user_paths) {
    SettingsPathInputs inputs =
        settings_path_inputs_for(settings_path_root("krdbg-settings-path"));
    inputs.override_path = inputs.app_data + "/flag/settings.json";
    inputs.environment_path = inputs.app_data + "/env/settings.json";
    inputs.workspace_root = inputs.app_data + "/workspace";

    const auto candidates = settings_json::settings_path_candidates(inputs);
    CHECK_EQ(candidates.size(), 1U);
    CHECK_EQ(candidates.front().path, inputs.override_path);
    CHECK(candidates.front().origin == SettingsPathOrigin::ExplicitOverride);
    CHECK(candidates.front().explicit_path);

    // An explicit path has no write fallback: a failure to write it is the
    // user's configured path failing, not a reason to write somewhere else.
    const SettingsLocation location =
        settings_json::resolve_settings_location(inputs);
    CHECK_EQ(location.path, inputs.override_path);
    CHECK(location.explicit_path);
    CHECK(location.write_fallbacks.empty());
}

KRDBG_TEST(settings_path_environment_override_beats_the_user_path) {
    SettingsPathInputs inputs =
        settings_path_inputs_for(settings_path_root("krdbg-settings-path"));
    inputs.environment_path = inputs.app_data + "/environment/settings.json";
    inputs.workspace_root = inputs.app_data + "/workspace";

    const auto candidates = settings_json::settings_path_candidates(inputs);
    CHECK_EQ(candidates.size(), 1U);
    CHECK_EQ(candidates.front().path, inputs.environment_path);
    CHECK(candidates.front().origin == SettingsPathOrigin::ExplicitEnvironment);
    CHECK(candidates.front().explicit_path);
    const SettingsLocation location =
        settings_json::resolve_settings_location(inputs);
    CHECK_EQ(location.path, inputs.environment_path);
    CHECK(location.explicit_path);
    CHECK(location.write_fallbacks.empty());
}

KRDBG_TEST(settings_path_user_chain_is_primary_local_workspace) {
    SettingsPathInputs inputs =
        settings_path_inputs_for(settings_path_root("krdbg-settings-path"));
    inputs.workspace_root = inputs.home + "/workspace";

    const auto candidates = settings_json::settings_path_candidates(inputs);
    CHECK_EQ(candidates.size(), 3U);
    CHECK(candidates[0].origin == SettingsPathOrigin::UserPrimary);
    CHECK(candidates[1].origin == SettingsPathOrigin::UserFallback);
    CHECK(candidates[2].origin == SettingsPathOrigin::Workspace);
    for (const SettingsPathCandidate& candidate : candidates) {
        CHECK(!candidate.explicit_path);
    }
    CHECK(forward_slashes(candidates[0].path).find("/krdbg/settings.json") !=
          std::string::npos);
    CHECK(forward_slashes(candidates[1].path).find("/krdbg/settings.json") !=
          std::string::npos);
    // The workspace fallback is a user file beside the project document; the
    // project document itself (.krdbg/settings.json) is never a candidate.
    CHECK(forward_slashes(candidates[2].path).find(
              "/.krdbg/user-settings.json") != std::string::npos);
    CHECK(forward_slashes(candidates[2].path).find("/.krdbg/settings.json") ==
          std::string::npos);

    // Without an explicitly configured workspace the chain ends at the local
    // fallback: the debugger never guesses a workspace.
    inputs.workspace_root.clear();
    const auto narrowed = settings_json::settings_path_candidates(inputs);
    CHECK_EQ(narrowed.size(), 2U);
}

KRDBG_TEST(settings_path_without_any_environment_is_session_only) {
    const SettingsPathInputs inputs;
    CHECK(settings_json::settings_path_candidates(inputs).empty());
    const SettingsLocation location =
        settings_json::resolve_settings_location(inputs);
    CHECK(location.path.empty());
    CHECK(location.write_fallbacks.empty());
}

KRDBG_TEST(settings_path_reads_the_first_existing_candidate) {
    const std::string root =
        settings_path_root("krdbg-settings-path-locate");
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    SettingsPathInputs inputs = settings_path_inputs_for(root);
    inputs.workspace_root = root + "/workspace";
    const auto candidates = settings_json::settings_path_candidates(inputs);
    CHECK_EQ(candidates.size(), 3U);

    // No file exists: the primary path is the one the first save creates, and
    // the LOCALAPPDATA/workspace paths are its write fallbacks.
    SettingsLocation location = settings_json::resolve_settings_location(inputs);
    CHECK(!location.exists);
    CHECK_EQ(location.path, candidates[0].path);
    CHECK_EQ(location.write_fallbacks.size(), 2U);

    // A document in the local fallback is read when the primary is absent, and
    // the file that was read stays the file that is written.
    write_settings_file(candidates[1].path);
    location = settings_json::resolve_settings_location(inputs);
    CHECK(location.exists);
    CHECK_EQ(location.path, candidates[1].path);
    CHECK(location.origin == SettingsPathOrigin::UserFallback);
    CHECK_EQ(location.write_fallbacks.size(), 1U);

    // A primary document outranks the local one whenever it exists.
    write_settings_file(candidates[0].path);
    location = settings_json::resolve_settings_location(inputs);
    CHECK(location.exists);
    CHECK_EQ(location.path, candidates[0].path);
    CHECK(location.origin == SettingsPathOrigin::UserPrimary);
    CHECK_EQ(location.write_fallbacks.size(), 2U);

    // Trailing separators on an environment base do not produce doubled
    // separators, and the same base supplied twice is offered once.
    inputs.app_data += "/";
    inputs.local_app_data = inputs.app_data;
    const auto deduped = settings_json::settings_path_candidates(inputs);
    CHECK_EQ(deduped.size(), 2U);
    CHECK(forward_slashes(deduped[0].path).find("//") == std::string::npos);
    std::filesystem::remove_all(root);
}

KRDBG_TEST(settings_explicit_path_never_gains_a_fallback) {
    SettingsPathInputs inputs =
        settings_path_inputs_for(settings_path_root("krdbg-settings-path"));
    inputs.override_path = inputs.app_data + "/blocked/settings.json";
    inputs.workspace_root = inputs.home + "/workspace";
    const SettingsLocation location =
        settings_json::resolve_settings_location(inputs);
    CHECK(!location.path.empty());
    CHECK(location.explicit_path);
    CHECK(location.write_fallbacks.empty());
}

// The recent history is a user-document field: a save through the same document
// writer the host uses must keep it, and the ProjectHost store/load pair must
// see the recorded entries on the next run.
KRDBG_TEST(settings_recent_entries_persist_in_the_user_document) {
    CompilerSettingsProvider cc;
    SettingsAggregator aggregator({&cc});
    const std::string root = settings_path_root("krdbg-settings-recent");
    std::filesystem::remove_all(root);
    const std::string alpha = root + "/alpha";
    const std::string beta = root + "/beta";
    std::filesystem::create_directories(alpha);
    std::filesystem::create_directories(beta);

    project::ProjectHost history;
    history.set_recent_writes_enabled(true);
    CHECK(history.record(alpha));
    CHECK(history.record(beta));
    SettingsDocument document;
    history.store(document);
    CHECK_EQ(document.recent_entries.size(), 2U);
    CHECK_EQ(document.recent_project_roots.size(), 2U);

    const std::string file = root + "/user/settings.json";
    std::string error;
    CHECK(settings_json::save_document_file(file, aggregator.schema(), document,
                                            error));
    SettingsDocument reloaded;
    CHECK(settings_json::load_document_file(file, aggregator.schema(), reloaded,
                                            error));
    project::ProjectHost restored;
    restored.load(reloaded);
    CHECK_EQ(restored.recent_entries().size(), 2U);
    // Most recent first, and the same roots the writer recorded.
    CHECK(restored.recent_roots() == history.recent_roots());
    // A host that never enables writes leaves the loaded history untouched.
    SettingsDocument before = reloaded;
    project::ProjectHost read_only;
    read_only.load(before);
    CHECK(!read_only.record(root + "/gamma"));
    CHECK(read_only.recent_entries() == restored.recent_entries());
    std::filesystem::remove_all(root);
}

// --- Build options reach the tools ---------------------------------------

KRDBG_TEST(build_chain_rejects_targets_the_debugger_cannot_build) {
    host::BuildChain chain(host::ToolchainPaths{});
    host::BuildOptions options;
    options.target = "kr16";
    const host::BuildResult result = chain.build("example.c", options);
    CHECK(!result.ok);
    CHECK(result.error.find("unsupported target 'kr16'") != std::string::npos);
    CHECK(result.error.find("kr32, kr216 or kr232") != std::string::npos);
    CHECK(result.commands.empty());

    options.target = "kr64";
    const host::BuildResult kr64 = chain.build("example.c", options);
    CHECK(!kr64.ok);
    CHECK(kr64.error.find("unsupported target 'kr64'") != std::string::npos);
}

KRDBG_TEST(build_chain_passes_compiler_settings_to_the_krc_command_line) {
    // A toolchain path that does not exist: the process cannot start, but the
    // command the chain composed is recorded before it runs. The catalog is the
    // checkout's installed layout, so the single-source runtime resolution
    // succeeds and reaches the first compile.
    host::ToolchainPaths paths;
    paths.krc = "krc-not-installed";
    paths.krld = "krld-not-installed";
    paths.sysroot = std::filesystem::path(KRDBG_SOURCE_ROOT).parent_path() /
                    "krc" / "sysroot";
    host::BuildChain chain(paths);
    host::BuildOptions options;
    options.target = "kr32";
    options.defines = {"KRDBG_SETTINGS_PROBE=7", "KRDBG_SECOND"};
    options.include_paths = {"C:/include/one", "include/two"};
    options.listing = true;
    const host::BuildResult result = chain.build("settings_probe.c", options);
    CHECK(!result.ok);
    CHECK(!result.commands.empty());
    if (result.commands.empty()) {
        return;
    }
    const std::vector<std::string>& command = result.commands.front();
    const auto has = [&command](const std::string& token) {
        return std::find(command.begin(), command.end(), token) !=
               command.end();
    };
    CHECK_EQ(command.front(), std::string("krc-not-installed"));
    CHECK(has("--target=kr32"));
    CHECK(has("-DKRDBG_SETTINGS_PROBE=7"));
    CHECK(has("-DKRDBG_SECOND"));
    CHECK(has("-IC:/include/one"));
    CHECK(has("-Iinclude/two"));
    CHECK(has("-l"));
}

KRDBG_TEST(build_chain_compiles_a_probe_with_settings_and_reports_the_commands) {
    const std::string prefix = environment_value("KRDBG_KRC_PREFIX");
    if (prefix.empty()) {
        // No installed toolchain in this configure: the command-line row above
        // still covers the wiring, and the suite stays green.
        return;
    }
    host::ToolchainPaths paths;
    std::string error;
    CHECK(host::discover_toolchain(prefix, paths, error));
    if (!host::discover_toolchain(prefix, paths, error)) {
        return;
    }
    host::BuildChain chain(paths);

    const std::filesystem::path work =
        std::filesystem::current_path() / "build" / "team-settings-core-host";
    std::filesystem::remove_all(work);
    std::filesystem::create_directories(work);
    {
        std::ofstream header(work / "settings_core_probe.h");
        header << "#define KRDBG_SETTINGS_PROBE 37\n";
        std::ofstream source(work / "settings_core_probe.c");
        source << "#include \"settings_core_probe.h\"\n"
                  "int main(void) {\n"
                  "    return KRDBG_SETTINGS_PROBE;\n"
                  "}\n";
    }

    host::BuildOptions options;
    options.target = "kr32";
    // The source cannot find the header without the configured include path, so
    // a green build proves cc.include_paths reached krc. (cc.defines is asserted
    // on the composed command line above: the krc 0.2.0 driver has no -D option
    // yet, so an end-to-end build cannot carry one.)
    options.include_paths = {work.string()};
    options.listing = true;
    options.map = true;
    options.gc_sections = true;
    options.base = "0x10000";
    options.entry = "_start";
    options.source_root = std::filesystem::path(KRDBG_SOURCE_ROOT).string();

    const host::BuildResult result =
        chain.build(work / "settings_core_probe.c", options);
    for (const std::vector<std::string>& command : result.commands) {
        std::string line;
        for (const std::string& argument : command) {
            if (!line.empty()) {
                line += ' ';
            }
            line += argument;
        }
        std::fprintf(stderr, "[ krc command ] %s\n", line.c_str());
    }
    CHECK(result.ok);
    if (!result.ok) {
        std::fprintf(stderr, "build failed: %s\n%s\n", result.error.c_str(),
                     result.log.c_str());
        return;
    }
    bool saw_compile = false;
    bool saw_link = false;
    for (const std::vector<std::string>& command : result.commands) {
        if (command.empty()) {
            continue;
        }
        const std::string executable = command.front();
        const auto has = [&command](const std::string& token) {
            return std::find(command.begin(), command.end(), token) !=
                   command.end();
        };
        if (executable.find("krc") != std::string::npos) {
            saw_compile = true;
            CHECK(has("--target=kr32"));
            CHECK(has("-I" + work.string()));
            CHECK(has("-l"));
        } else if (executable.find("krld") != std::string::npos) {
            saw_link = true;
            CHECK(has("--base=0x10000"));
            CHECK(has("--entry=_start"));
            CHECK(has("--gc-sections"));
            CHECK(has("--map=" + result.image.string() + ".map"));
            CHECK(has("--source-root=" + options.source_root));
        }
    }
    CHECK(saw_compile);
    CHECK(saw_link);
    // ld.map and as.listing are not just command-line tokens: the files exist.
    const std::filesystem::path object =
        std::filesystem::current_path() / "build" / "krdbg-host" /
        "settings_core_probe.kro";
    CHECK(std::filesystem::exists(object.string() + ".lst"));
    CHECK(std::filesystem::exists(result.image.string() + ".map"));
    std::filesystem::remove_all(work);
}
