#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "krdbg/settings.h"
#include "settings_json.h"

namespace krdbg {

// The VM targets this host can build for and load: the compiler's runnable
// targets. kr16 is out of scope for the tree; kr64 has a profile but no code
// generator. `cc.target` is the one build-target selection the dialog shows;
// `BuildOptions` and the load path validate against the same list, so a value
// the selector cannot produce never reaches a tool. The tests assert this list
// against the compiler's target table, so a new backend cannot slip in here
// unnoticed.
const std::vector<std::string>& supported_targets();
bool is_supported_target(std::string_view target_id);
// "kr32, kr216 or kr232", for one-line diagnostics.
std::string supported_targets_text();

// Compiler settings exposed to the schema-driven dialog and the host build
// chain. IDs and groups are local to the provider; SettingsAggregator prefixes
// them with `cc.` so the dialog sees stable, collision-free ids.
//
// Only settings the build chain actually passes to krc are published: target,
// optimization, defines and include paths. krc always emits warnings and debug
// information and exposes no switch for either, so a Warnings/Debug-info toggle
// here would be a value nobody reads.
struct CompilerSettings {
    std::string target = "kr32";
    std::string optimization = "-O2";
    std::vector<std::string> defines;
    std::vector<std::string> include_paths;
};

class CompilerSettingsProvider final : public ISettingsProvider {
public:
    explicit CompilerSettingsProvider(CompilerSettings initial = {});

    std::string id() const override { return "cc"; }
    SettingsSchema schema() const override;
    SettingsSnapshot values() const override;
    SettingsApplyResult apply(const SettingsSnapshot& values) override;

    const CompilerSettings& settings() const { return settings_; }

private:
    CompilerSettings settings_;
};

// Linker settings the host passes to krld. `base` is honoured only for a kr32
// image: a kr232 container records its own base and a kr216 image is
// self-addressed, so the value is inert there. `gc_sections` defaults on for
// kr216 through its target-default row; a user or project value of false is the
// explicit opt-out. `strip` is not published because krld exposes no way to drop
// debug sections; a toggle would be a value nothing reads.
struct LinkerSettings {
    std::string base = "0x10000";
    std::string entry = "_start";
    bool map = false;
    bool gc_sections = false;
};

class LinkerSettingsProvider final : public ISettingsProvider {
public:
    explicit LinkerSettingsProvider(LinkerSettings initial = {});

    std::string id() const override { return "ld"; }
    SettingsSchema schema() const override;
    SettingsSnapshot values() const override;
    SettingsApplyResult apply(const SettingsSnapshot& values) override;

    const LinkerSettings& settings() const { return settings_; }

private:
    LinkerSettings settings_;
};

// The assembler settings the host can honour. krc has one assembly syntax and
// no assembler base option (a base is a link-time fact, so it lives in
// LinkerSettings); the listing is the one genuinely supportable control.
struct AssemblerSettings {
    bool listing = false;
};

class AssemblerSettingsProvider final : public ISettingsProvider {
public:
    explicit AssemblerSettingsProvider(AssemblerSettings initial = {});

    std::string id() const override { return "as"; }
    SettingsSchema schema() const override;
    SettingsSnapshot values() const override;
    SettingsApplyResult apply(const SettingsSnapshot& values) override;

    const AssemblerSettings& settings() const { return settings_; }

private:
    AssemblerSettings settings_;
};

struct DebugSettings {
    std::vector<std::string> source_roots;
    bool stop_at_main = true;
    std::int64_t instruction_limit = 0;
};

class DebugSettingsProvider final : public ISettingsProvider {
public:
    explicit DebugSettingsProvider(DebugSettings initial = {});

    std::string id() const override { return "dbg"; }
    SettingsSchema schema() const override;
    SettingsSnapshot values() const override;
    SettingsApplyResult apply(const SettingsSnapshot& values) override;

    const DebugSettings& settings() const { return settings_; }

private:
    DebugSettings settings_;
};

// Debugger presentation preferences. They are app-level, so every descriptor is
// Shared: the same COM scrollback and video pop-out size follow the user from VM
// to VM. There are two independent font scales: `font_scale` is the debugger's
// own UI/code text (toolbar, panels, status bar, settings dialog) and
// `display_font_scale` is the guest DISPLAY terminal's panel/pop-out text. They
// were one setting before; keeping them separate lets the terminal stay
// readable when the debugger text is at 100%, and a change to one never reflows
// the other.
// The surface reads these at startup and after APPLY; the values are live, not a
// record of built-in behaviour.
struct PresentationSettings {
    std::int64_t com_scrollback = 5000;      // lines kept in the COM panel
    std::int64_t com_input_cap = 4096;       // bytes buffered for the guest
    std::int64_t video_popout_width = 640;   // popped-out video window, pixels
    std::int64_t video_popout_height = 480;
    std::string video_fit = "fit";           // "fit" or "one-to-one"
    std::int64_t font_scale = 100;           // debugger UI/code text, percent
    std::int64_t display_font_scale = 130;   // guest DISPLAY text, percent
    // One-shot automatic Continue on the first interactive Home at startup.
    // Off leaves Home visible; it never retries or falls back.
    bool auto_continue = true;
};

class PresentationSettingsProvider final : public ISettingsProvider {
public:
    explicit PresentationSettingsProvider(PresentationSettings initial = {});

    std::string id() const override { return "ui"; }
    SettingsSchema schema() const override;
    SettingsSnapshot values() const override;
    SettingsApplyResult apply(const SettingsSnapshot& values) override;

    const PresentationSettings& settings() const { return settings_; }

private:
    PresentationSettings settings_;
};

// What a per-target default describes.
enum class TargetDefaultClass {
    // A guest-visible capability the VM fixes (console queue depth, keyboard
    // FIFO, framebuffer aperture, default video mode). It is read-only: shown to
    // the user, never written to a settings document.
    Capability,
    // An emulated-device setting the VM API lets the host change. Editable, and
    // stored in the target's section when the setting exists.
    Device,
    // A default the host owns for this target (today: compiler optimization).
    Setting,
};

struct TargetDefaultValue {
    std::string setting_id;  // fully-qualified descriptor id, e.g. "cc.optimization"
    SettingValue value;
    TargetDefaultClass kind = TargetDefaultClass::Setting;
    // Why the value is what it is; names a provisional owner where the evidence
    // is not final. The VM's own code replaces the row when it owns its defaults.
    std::string provenance;
};

// The per-target defaults table, keyed by the stable target id the compiler
// publishes ("kr32", "kr216", "kr232"). Only values that are known are listed: a
// developer's source-tree path or a machine-specific memory size is user/project
// configuration, never a baked default. An unknown target has no rows; the
// descriptor defaults then apply.
const std::vector<TargetDefaultValue>& target_defaults(std::string_view target_id);

std::optional<SettingValue> target_default(std::string_view target_id,
                                           std::string_view setting_id);

// The schema settings documents are parsed against: the aggregated schema plus
// the retired `vm.target` id. A document written by an older host still carries
// that duplicate selector; parsing it against this schema keeps the value so
// `normalize_target_selection` can migrate it instead of dropping it as an
// unknown key. The synthetic descriptor never becomes part of the live schema,
// so the dialog cannot show it.
SettingsSchema legacy_document_schema(const SettingsSchema& schema);

// Normalises the one build-target selection in a user or project document:
// - a valid retired `vm.target` (or a `cc.target` left in a target section) is
//   promoted to the shared `cc.target`;
// - a value this host cannot build for (kr16, kr64, a typo) is dropped;
// - when `authoritative_target` is non-empty (the loaded image or an explicit
//   --target), a persisted selection it contradicts is dropped, because the
//   program on screen has already fixed the machine.
// Returns one diagnostic per change, suitable for the host's error channel. The
// function is idempotent: the second call on a normalised document is silent.
// Until the host saves, the file keeps its bytes; a save then writes the
// normalised document.
std::vector<std::string> normalize_target_selection(
    SettingsDocument& document,
    std::string_view authoritative_target = {});

} // namespace krdbg
