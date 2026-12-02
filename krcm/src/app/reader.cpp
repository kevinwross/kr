#include "krcm/app/reader.h"

#include <cstddef>
#include <optional>
#include <string_view>
#include <vector>

namespace krcm::app {

Reader::Reader(const surface2::Parsed& parsed) noexcept
    : parsed_(&parsed), consumed_(surface2::spec().options.size(), 0) {}

std::string_view Reader::command() const noexcept {
    return parsed_ != nullptr && parsed_->command != nullptr ? parsed_->command->name
                                                             : std::string_view{};
}

std::string_view Reader::image() const noexcept {
    return parsed_ != nullptr ? parsed_->image : std::string_view{};
}

std::span<const std::string_view> Reader::guest_args() const noexcept {
    return parsed_ != nullptr
               ? std::span<const std::string_view>(parsed_->guest_args.data(),
                                                   parsed_->guest_args.size())
               : std::span<const std::string_view>{};
}
std::optional<std::size_t> Reader::index_of(std::string_view name) noexcept {
    const auto& options = surface2::spec().options;
    for (std::size_t index = 0; index < options.size(); ++index) {
        if (options[index].name == name) {
            return index;
        }
    }
    return std::nullopt;
}

void Reader::mark(std::size_t index) noexcept {
    if (index < consumed_.size()) {
        consumed_[index] = 1;
    }
}

bool Reader::flag(std::string_view name) noexcept {
    const auto index = index_of(name);
    if (!index) {
        return false;
    }
    const auto& value = parsed_->values[*index];
    if (value.set) {
        mark(*index);
    }
    return value.flag;
}

Opt<std::uint64_t> Reader::number(std::string_view name) noexcept {
    const auto index = index_of(name);
    if (!index) {
        return {};
    }
    const auto& value = parsed_->values[*index];
    if (!value.set) {
        return {};
    }
    mark(*index);
    return Opt<std::uint64_t>{value.number, true};
}

Opt<std::string_view> Reader::text(std::string_view name) noexcept {
    const auto index = index_of(name);
    if (!index) {
        return {};
    }
    const auto& value = parsed_->values[*index];
    if (!value.set) {
        return {};
    }
    mark(*index);
    return Opt<std::string_view>{value.text, true};
}

bool Reader::has(std::string_view name) noexcept {
    const auto index = index_of(name);
    if (!index) {
        return false;
    }
    const bool set = parsed_->values[*index].set;
    if (set) {
        mark(*index);
    }
    return set;
}

std::vector<std::string_view> Reader::texts(std::string_view name) noexcept {
    const auto index = index_of(name);
    if (!index) {
        return {};
    }
    mark(*index);
    return parsed_->repeat_values[*index];
}

std::vector<std::string_view> Reader::unconsumed() const {
    std::vector<std::string_view> names;
    const auto& options = surface2::spec().options;
    for (std::size_t index = 0; index < options.size(); ++index) {
        if (!consumed_[index] && parsed_->values[index].set) {
            names.push_back(options[index].name);
        }
    }
    return names;
}

}  // namespace krcm::app
