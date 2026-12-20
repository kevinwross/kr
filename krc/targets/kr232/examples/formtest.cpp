// formtest.cpp - a three-line person form on the kr232 text display.
//
// It exercises the v3 guest display API:
//   * display_get_grid / display_get_cursor for geometry and caret queries;
//   * display_clear_cells / display_clear_to_eol to erase fields without printing spaces;
//   * display_read_line(..., prefill) to edit first name, last name and birthday in place.
//
// The three editable lines are the form: first name, last name, birthday. The host line
// editor echoes the prefilled text with the caret after it; Enter accepts a field.

#include <stdint.h>

extern "C" {
#include <krc/display.h>
}

namespace {

constexpr int kFieldColumn = 12;
constexpr int kFieldWidth = 28;
constexpr int kTitleRow = 0;
constexpr int kFirstRow = 2;
constexpr int kLastRow = 3;
constexpr int kBirthdayRow = 4;
constexpr int kStatusRow = 6;

struct Person {
    char first[16];
    char last[16];
    char birthday[12];
};

void copy_text(char* destination, const char* source, int capacity) {
    int index = 0;
    while (source[index] != 0 && index + 1 < capacity) {
        destination[index] = source[index];
        ++index;
    }
    destination[index] = 0;
}

int text_length(const char* text) {
    int length = 0;
    while (text[length] != 0) {
        ++length;
    }
    return length;
}

bool draw_at(int row, int column, const char* text) {
    const struct display_cursor_info cursor = {
        static_cast<uint16_t>(row), static_cast<uint16_t>(column), 0};
    if (display_cursor(&cursor) != DISPLAY_OK) {
        return false;
    }
    return display_puts(text) == DISPLAY_OK;
}

void clear_field(int row) {
    const struct display_cursor_info cursor = {
        static_cast<uint16_t>(row), static_cast<uint16_t>(kFieldColumn), 0};
    (void)display_cursor(&cursor);
    (void)display_clear_cells(kFieldWidth);
    (void)display_cursor(&cursor);
    (void)display_clear_to_eol();
}

void draw_field(int row, const char* label, const char* value) {
    (void)draw_at(row, 0, label);
    clear_field(row);
    (void)draw_at(row, kFieldColumn, value);
}

void clear_status_row() {
    const struct display_cursor_info cursor = {
        static_cast<uint16_t>(kStatusRow), 0, 0};
    (void)display_cursor(&cursor);
    (void)display_clear_to_eol();
}

void draw_form(const Person& person) {
    (void)display_clear();
    (void)draw_at(kTitleRow, 0, "Person record - edit the three fields");
    draw_field(kFirstRow, "First:      ", person.first);
    draw_field(kLastRow, "Last:       ", person.last);
    draw_field(kBirthdayRow, "Birthday:   ", person.birthday);
    (void)draw_at(kStatusRow, 0, "Enter accepts a field; end of input leaves the form.");
}

bool edit_field(int row, const char* label, char* value, int capacity) {
    draw_field(row, label, value);
    const struct display_cursor_info cursor = {
        static_cast<uint16_t>(row), static_cast<uint16_t>(kFieldColumn), 1};
    if (display_cursor(&cursor) != DISPLAY_OK) {
        return false;
    }
    for (;;) {
        const int status = display_read_line(value, capacity, value);
        if (status >= 0) {
            draw_field(row, label, value);
            return true;
        }
        if (status == DISPLAY_END_OF_INPUT) {
            return false;
        }
        if (status != DISPLAY_NOT_READY) {
            return false;
        }
    }
}

}  // namespace

int main() {
    // Exercise a host grid resize: 100 columns by 40 rows, unlocked so a later
    // caller can request another size. SET_GRID takes rows first, then columns.
    if (display_set_grid(40, 100, 0) != DISPLAY_OK) {
        return 6;
    }
    struct display_cursor_info cursorInfo;
    int display_cursor(const struct display_cursor_info *cursor);
    (void)display_get_cursor(&cursorInfo);
    cursorInfo.row = 10;
    cursorInfo.col = 10;
    cursorInfo.visible = 1;
    (void)display_cursor(&cursorInfo);
    display_puts("40 x 100");

    while(display_get_key() != 0x0D) { }

    if (display_set_grid(50, 132, 0) != DISPLAY_OK) {
        return 6;
    }
    display_puts("50 x 132");

    while(display_get_key() != 0x0D) { }

     if (display_set_grid(30, 80, 0) != DISPLAY_OK) {
        return 6;
    }
    display_puts("30 x 80");
    
    while(display_get_key() != 0x0D) { }


    display_clear();

    struct display_grid grid;
    if (display_get_grid(&grid) != DISPLAY_OK) {
        return 1;
    }
    if (grid.rows < 8 || grid.cols < 48) {
        return 2;
    }

    Person person = {};
    copy_text(person.first, "Ada", static_cast<int>(sizeof person.first));
    copy_text(person.last, "Lovelace", static_cast<int>(sizeof person.last));
    copy_text(person.birthday, "1815-12-10",
              static_cast<int>(sizeof person.birthday));
    draw_form(person);

    // A caller that wants the actual caret after drawing can query it.
    struct display_cursor_info saved;
    (void)display_get_cursor(&saved);

    if (!edit_field(kFirstRow, "First:      ", person.first,
                    static_cast<int>(sizeof person.first))) {
        return 3;
    }
    if (!edit_field(kLastRow, "Last:       ", person.last,
                    static_cast<int>(sizeof person.last))) {
        return 4;
    }
    if (!edit_field(kBirthdayRow, "Birthday:   ", person.birthday,
                    static_cast<int>(sizeof person.birthday))) {
        return 5;
    }

    // Restore the caret the caller had before editing, then show the saved record.
    (void)display_cursor(&saved);
    clear_status_row();
    (void)draw_at(kStatusRow, 0, "Saved:");
    (void)draw_at(kStatusRow, 7, person.first);
    (void)draw_at(kStatusRow, 8 + text_length(person.first), person.last);
    return 0;
}
