#include <doctest.h>

#include <cstdint>
#include <string>
#include <vector>

#include "linker/archive.h"

namespace {

void append_header(std::vector<std::uint8_t>& archive, const std::string& name,
                   std::size_t size) {
    std::string header(60, ' ');
    header.replace(0, name.size(), name);
    const auto text = std::to_string(size);
    header.replace(48, text.size(), text);
    header[58] = '`';
    header[59] = '\n';
    archive.insert(archive.end(), header.begin(), header.end());
}

void append_member(std::vector<std::uint8_t>& archive, const std::string& name,
                   const std::string& data) {
    append_header(archive, name, data.size());
    archive.insert(archive.end(), data.begin(), data.end());
    if ((data.size() & 1u) != 0) {
        archive.push_back('\n');
    }
}

// Same header shape with numeric fields right-justified in their blank-padded
// field, the style that made `parse_size` reject an archive at its `//` header.
void append_header_right(std::vector<std::uint8_t>& archive, const std::string& name,
                         std::size_t size) {
    std::string header(60, ' ');
    header.replace(0, name.size(), name);
    const auto text = std::to_string(size);
    header.replace(48 + (10 - text.size()), text.size(), text);
    header[58] = '`';
    header[59] = '\n';
    archive.insert(archive.end(), header.begin(), header.end());
}

void append_member_right(std::vector<std::uint8_t>& archive, const std::string& name,
                         const std::string& data) {
    append_header_right(archive, name, data.size());
    archive.insert(archive.end(), data.begin(), data.end());
    if ((data.size() & 1u) != 0) {
        archive.push_back('\n');
    }
}

}  // namespace

TEST_CASE("archive reader returns members and skips padding") {
    std::vector<std::uint8_t> archive = {'!', '<', 'a', 'r', 'c', 'h', '>', '\n'};
    append_member(archive, "one.o/", "abc");
    append_member(archive, "two.o/", "de");

    std::vector<krc::linker::ArchiveMember> members;
    std::string error;
    REQUIRE_MESSAGE(krc::linker::read_archive(archive, members, error), error);
    REQUIRE_EQ(members.size(), 2);
    CHECK_EQ(members[0].name, "one.o");
    CHECK_EQ(std::string(reinterpret_cast<const char*>(members[0].data.data()),
                         members[0].data.size()),
             "abc");
    CHECK_EQ(members[1].name, "two.o");
    CHECK_EQ(members[1].data.size(), 2);
}

TEST_CASE("archive reader rejects a truncated member") {
    std::vector<std::uint8_t> archive = {'!', '<', 'a', 'r', 'c', 'h', '>', '\n'};
    append_header(archive, "bad.o/", 32);
    archive.push_back('x');
    std::vector<krc::linker::ArchiveMember> members;
    std::string error;
    CHECK_FALSE(krc::linker::read_archive(archive, members, error));
    CHECK_FALSE(error.empty());
}

TEST_CASE("archive reader resolves GNU // long-name table entries") {
    // The standard GNU ar layout: `//` table first, `/offset` references, an
    // odd-sized table followed by its pad byte.
    const std::string first = "averyverylongmember.o";
    const std::string second = "a/very/long/member/name.o";
    const std::string table = first + "/\n" + second + "/\n";
    std::vector<std::uint8_t> archive = {'!', '<', 'a', 'r', 'c', 'h', '>', '\n'};
    append_member(archive, "//", table);
    append_member(archive, "/0", "abc");
    append_member(archive, "/" + std::to_string(first.size() + 2), "de");

    std::vector<krc::linker::ArchiveMember> members;
    std::string error;
    REQUIRE_MESSAGE(krc::linker::read_archive(archive, members, error), error);
    REQUIRE_EQ(members.size(), 2);
    CHECK_EQ(members[0].name, first);
    CHECK_EQ(members[1].name, second);
    CHECK_EQ(std::string(reinterpret_cast<const char*>(members[0].data.data()),
                         members[0].data.size()),
             "abc");
    CHECK_EQ(std::string(reinterpret_cast<const char*>(members[1].data.data()),
                         members[1].data.size()),
             "de");
}

TEST_CASE("archive reader accepts right-justified GNU ar numeric fields") {
    // DGX Low: the size-field parse rejected a `//` long-name archive whose
    // numeric fields were right-justified (leading blanks). The reader should
    // accept both padding styles, skip the `/` and `/SYM64/` symbol tables, and
    // handle BSD `#1/` extended names in the same pass.
    const std::string first = "averylongname_alpha.o";
    const std::string second = "some/other/longpath_beta.o";
    const std::string table = first + "/\n" + second + "/\n";
    std::vector<std::uint8_t> archive = {'!', '<', 'a', 'r', 'c', 'h', '>', '\n'};
    append_member_right(archive, "/", std::string("\0\0\0\0", 4));
    append_member_right(archive, "/SYM64/", std::string("\0\0\0\0\0\0\0\0", 8));
    append_member_right(archive, "//", table);
    append_member_right(archive, "/0", "abc");
    append_member_right(archive, "/" + std::to_string(first.size() + 2), "de");
    const std::string bsd_name = "bsd_extended_name.o";
    append_member_right(archive, "#1/" + std::to_string(bsd_name.size()),
                        bsd_name + "fg");

    std::vector<krc::linker::ArchiveMember> members;
    std::string error;
    REQUIRE_MESSAGE(krc::linker::read_archive(archive, members, error), error);
    REQUIRE_EQ(members.size(), 3);
    CHECK_EQ(members[0].name, first);
    CHECK_EQ(members[1].name, second);
    CHECK_EQ(members[2].name, bsd_name);
    CHECK_EQ(std::string(reinterpret_cast<const char*>(members[0].data.data()),
                         members[0].data.size()),
             "abc");
    CHECK_EQ(std::string(reinterpret_cast<const char*>(members[2].data.data()),
                         members[2].data.size()),
             "fg");
}

TEST_CASE("archive reader refuses unresolvable long-name references") {
    // M-34: a member whose long-name reference cannot be resolved used to be
    // skipped silently, contrary to the documented eager expansion.
    {
        std::vector<std::uint8_t> archive = {'!', '<', 'a', 'r', 'c', 'h', '>', '\n'};
        append_member(archive, "//", "short.o/\n");
        append_member(archive, "/99", "abc");
        std::vector<krc::linker::ArchiveMember> members;
        std::string error;
        CHECK_FALSE(krc::linker::read_archive(archive, members, error));
        CHECK(error.find("long-name reference") != std::string::npos);
        CHECK(error.find("/99") != std::string::npos);
    }
    {
        std::vector<std::uint8_t> archive = {'!', '<', 'a', 'r', 'c', 'h', '>', '\n'};
        append_member(archive, "#1/99", "abc");
        std::vector<krc::linker::ArchiveMember> members;
        std::string error;
        CHECK_FALSE(krc::linker::read_archive(archive, members, error));
        CHECK(error.find("extended name length") != std::string::npos);
    }
    {
        std::vector<std::uint8_t> archive = {'!', '<', 'a', 'r', 'c', 'h', '>', '\n'};
        append_member(archive, "", "abc");
        std::vector<krc::linker::ArchiveMember> members;
        std::string error;
        CHECK_FALSE(krc::linker::read_archive(archive, members, error));
        CHECK(error.find("empty name") != std::string::npos);
    }
}
