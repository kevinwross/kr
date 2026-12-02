// The executable's translation unit. main() lives in krcm::app_entry and the
// machine, options and commands live in kr32_app; this file only gives the
// executable a unit of its own so the archive members are pulled in by the link.
namespace kr32 {
namespace {
[[maybe_unused]] constexpr int kSurface2Executable = 2;
}  // namespace
}  // namespace kr32
