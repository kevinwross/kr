#include "doctest.h"

#include "kr32/container/container.h"
#include "kr32/core/machine.h"
#include "kr32/debug/debug.h"
#include "kr32/isa/encoding.h"
#include "kr32/vm/host.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr std::uint32_t kBase = 0x0001'0000U;
constexpr std::uint32_t kGuestBuffer = 0x0004'0000U;

std::vector<std::uint8_t> syscall_bytes(std::uint32_t vector) {
    kr32::isa::Instruction instruction{};
    instruction.opcode = 0x41; // SYSCALL
    instruction.immediate = static_cast<std::int16_t>(vector);
    kr32::isa::Encoded encoded{};
    REQUIRE(kr32::isa::encode(instruction, encoded));
    std::vector<std::uint8_t> bytes;
    for (std::uint8_t index = 0; index < encoded.count; ++index) {
        for (unsigned shift = 0; shift < 32; shift += 8) {
            bytes.push_back(
                static_cast<std::uint8_t>((encoded.words[index] >> shift) & 0xFFU));
        }
    }
    return bytes;
}

kr32::container::Image syscall_image(std::uint32_t vector) {
    const std::vector<std::uint8_t> code = syscall_bytes(vector);
    kr32::container::Image image;
    image.type = kr32::container::ImageType::Executable;
    image.entry = kBase;
    image.base = kBase;
    kr32::container::Section text;
    text.name = ".text";
    text.type = kr32::container::SectionType::Text;
    text.flags = kr32::container::Alloc | kr32::container::Execute;
    text.alignment = 4;
    text.address = kBase;
    text.data = code;
    text.size = static_cast<std::uint32_t>(code.size());
    image.sections.push_back(std::move(text));
    // Session::load always parses a debug payload; one empty record is enough.
    kr32::container::Section debug;
    debug.name = ".debug_info";
    debug.type = kr32::container::SectionType::Debug;
    debug.data = {0};
    debug.size = 1;
    image.sections.push_back(std::move(debug));
    return image;
}

bool load_syscall(kr32::debug::Session& session, std::uint32_t vector) {
    std::string error;
    return session.load(syscall_image(vector), error);
}

} // namespace

TEST_CASE("Host::handle dispatches the shared host-owned vectors") {
    kr32::vm::HostOptions options;
    options.args = {"one", "two"};
    options.echo_console = false;
    kr32::vm::Host host(options);
    kr32::core::Machine machine(kr32::core::Machine::Options{1U * 1024U * 1024U, 0, false});
    host.install(machine);

    machine.set_reg(0, 0);
    REQUIRE(host.handle(machine, kr32::vm::syscall::Argc));
    CHECK(machine.reg(0) == 2U);

    machine.set_reg(0, 99);
    REQUIRE(host.handle(machine, kr32::vm::syscall::Close));
    CHECK(machine.reg(0) == kr32::vm::host_error::Invalid);

    // A vector the Session leaves to the guest: the Host claims it.
    machine.set_reg(0, kGuestBuffer);
    machine.set_reg(1, 64);
    REQUIRE(host.handle(machine, kr32::vm::syscall::GetCwd));
    CHECK(machine.reg(0) >= 1U);
}

TEST_CASE("the debugger Session overlays its console, input and arguments on the host dispatch") {
    kr32::debug::Session session;
    session.set_arguments({"alpha", "beta"});
    session.set_input("Z");
    kr32::core::Machine& machine = session.machine();

    REQUIRE(load_syscall(session, 33)); // putchar goes to the Session console
    machine.set_reg(0, 'Q');
    CHECK(session.step().kind == kr32::core::StepResult::Kind::Retired);
    CHECK(session.console() == "Q");

    REQUIRE(load_syscall(session, 34)); // getchar reads the Session input queue
    machine.set_reg(0, 0);
    CHECK(session.step().kind == kr32::core::StepResult::Kind::Retired);
    CHECK(machine.reg(0) == static_cast<std::uint32_t>('Z'));

    REQUIRE(load_syscall(session, 42)); // argc comes from Session::arguments_
    CHECK(session.step().kind == kr32::core::StepResult::Kind::Retired);
    CHECK(machine.reg(0) == 2U);

    REQUIRE(load_syscall(session, 43)); // arg comes from Session::arguments_
    machine.set_reg(0, 0);
    machine.set_reg(1, kGuestBuffer);
    machine.set_reg(2, 8);
    CHECK(session.step().kind == kr32::core::StepResult::Kind::Retired);
    CHECK(machine.reg(0) == 5U);
    std::string copied;
    for (std::uint32_t index = 0; index < 5U; ++index) {
        std::uint8_t value = 0;
        REQUIRE(machine.read8(kGuestBuffer + index, value));
        copied.push_back(static_cast<char>(value));
    }
    CHECK(copied == "alpha");
}

TEST_CASE("the debugger Session delegates host vectors and still declines path services") {
    kr32::debug::Session session;
    kr32::core::Machine& machine = session.machine();

    REQUIRE(load_syscall(session, 50)); // thread_self is Host-owned
    CHECK(session.step().kind == kr32::core::StepResult::Kind::Retired);
    CHECK(machine.reg(0) == 1U);

    REQUIRE(load_syscall(session, 36)); // close (a file vector) is Host-owned
    machine.set_reg(0, 99);
    CHECK(session.step().kind == kr32::core::StepResult::Kind::Retired);
    CHECK(machine.reg(0) == kr32::vm::host_error::Invalid);

    // GetCwd (56) is in the 52..59 block the Session leaves to the guest: the
    // handler declines it, so the SYSCALL is raised instead of retiring.
    constexpr std::uint32_t kSentinel = 0x1234'5678U;
    REQUIRE(load_syscall(session, 56));
    machine.set_reg(0, kSentinel);
    machine.set_reg(1, 64);
    const kr32::core::StepResult declined = session.step();
    CHECK(declined.kind != kr32::core::StepResult::Kind::Retired);
    CHECK(machine.reg(0) == kSentinel);
}
