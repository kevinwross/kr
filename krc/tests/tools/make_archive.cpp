// Writes a deterministic Unix `ar` archive from member files, for the linker
// rows that exercise an archive input. The toolchain ships no archiver and the
// host platforms do not agree on an `ar` on PATH, so the test target owns the
// small writer the format needs. Members keep their argument order; short names
// use the 16-byte field, and longer names go to the GNU `//` long-name table
// the reader supports. All metadata is fixed so two runs write one byte string.
#include <cstddef>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

namespace {

std::string read_file(const std::string& path, bool& ok) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        ok = false;
        return {};
    }
    std::string bytes((std::istreambuf_iterator<char>(input)),
                      std::istreambuf_iterator<char>());
    ok = input.good() || input.eof();
    return bytes;
}

std::string member_name(const std::string& path) {
    const auto slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

void append_member(std::string& archive, const std::string& name_field,
                   const std::string& data) {
    std::string header(60, ' ');
    header.replace(0, name_field.size(), name_field);
    header[16] = '0';                 // mtime
    header[28] = '0';                 // uid
    header[34] = '0';                 // gid
    header.replace(40, 6, "100644");  // mode
    const std::string size = std::to_string(data.size());
    header.replace(48, size.size(), size);
    header[58] = '`';
    header[59] = '\n';
    archive += header;
    archive += data;
    if ((data.size() & 1u) != 0) {
        archive.push_back('\n');
    }
}

std::string name_field(const std::string& name) {
    std::string field(16, ' ');
    if (name.size() <= 15) {
        const std::string short_name = name + "/";
        field.replace(0, short_name.size(), short_name);
    }
    return field;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::cerr << "usage: make_archive OUTPUT MEMBER...\n";
        return 2;
    }
    const std::string output = argv[1];
    std::vector<std::string> names;
    std::vector<std::string> members;
    std::string long_names;
    std::vector<std::string> long_offsets;
    for (int index = 2; index < argc; ++index) {
        bool ok = true;
        std::string data = read_file(argv[index], ok);
        if (!ok) {
            std::cerr << "make_archive: cannot read " << argv[index] << '\n';
            return 1;
        }
        const std::string name = member_name(argv[index]);
        names.push_back(name);
        members.push_back(std::move(data));
        if (name.size() > 15) {
            long_offsets.push_back(std::to_string(long_names.size()));
            long_names += name + "/\n";
        } else {
            long_offsets.emplace_back();
        }
    }

    std::string archive = "!<arch>\n";
    if (!long_names.empty()) {
        append_member(archive, "//", long_names);
    }
    for (std::size_t index = 0; index < members.size(); ++index) {
        std::string field = name_field(names[index]);
        if (!long_offsets[index].empty()) {
            field = "/" + long_offsets[index];
            field.resize(16, ' ');
        }
        append_member(archive, field, members[index]);
    }

    std::ofstream stream(output, std::ios::binary | std::ios::trunc);
    if (!stream) {
        std::cerr << "make_archive: cannot write " << output << '\n';
        return 1;
    }
    stream.write(archive.data(), static_cast<std::streamsize>(archive.size()));
    if (!stream) {
        std::cerr << "make_archive: write failed for " << output << '\n';
        return 1;
    }
    return 0;
}
