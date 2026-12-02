// The executable's translation unit. main() lives in krcm::app_entry and the
// machine, options and display live in kr232_app; this file only gives the
// executable a unit of its own so the archive members are pulled in by the link.
namespace kr232 {
namespace {
[[maybe_unused]] constexpr int kSurface2Executable = 2;
}  // namespace
}  // namespace kr232
