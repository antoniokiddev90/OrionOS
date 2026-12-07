#include "../orion-gui/orion_gui.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dirent.h>
#include <unistd.h>
#define DE_APP_NONE 0
#define DE_APP_TERM 1
#define DE_APP_NOTES 2
#define DE_APP_TASKS 3
#define DE_APP_FILES 4
#define DE_MAX_LAUNCHERS 32
#define DE_LAUNCHER_NAME_SIZE 64
#define DE_LAUNCHER_EXEC_SIZE 192
#define DE_LAUNCHER_FILE_SIZE 96
#define DE_EXEC_ARGUMENT_MAX 15
#define DE_EXEC_ARGUMENT_SIZE 192
#define DE_MAX_TASKS 16
#define DE_MAX_FILES 24
#define DE_TERM_LINES 16
#define DE_TERM_LINE_SIZE 112
#define DE_NOTE_SIZE 4096
#define DE_FILE_NAME_SIZE 96
#define DE_PREVIEW_SIZE 1024
#define DE_COLOR_BACKGROUND 0x00101922
#define DE_COLOR_PANEL 0x0019232E
#define DE_COLOR_PANEL_LIGHT 0x00232F3B
#define DE_COLOR_WINDOW 0x00151E27
#define DE_COLOR_TITLE 0x002C4052
#define DE_COLOR_ACCENT 0x00499ADB
#define DE_COLOR_ACCENT_DARK 0x002B6F9F
#define DE_COLOR_TEXT 0x00EAF0F5
#define DE_COLOR_MUTED 0x009EADBA
#define DE_COLOR_BORDER 0x00435462
#define DE_COLOR_GREEN 0x005AC28A
#define DE_COLOR_RED 0x00E16D68
struct de_task {
    char text[80];
    int done;
};
struct de_launcher {
    char name[DE_LAUNCHER_NAME_SIZE];
    char exec[DE_LAUNCHER_EXEC_SIZE];
    char file[DE_LAUNCHER_FILE_SIZE];
    int internal_app;
};
struct de_state {
    struct orion_gui_context gui;
    int active_app;
    int menu_open;
    size_t launcher_count;
    size_t menu_selected;
    size_t menu_scroll;
    struct de_launcher launchers[DE_MAX_LAUNCHERS];
    char gui_marker[64];
    char menu_status[64];
    int shift_down;
    int control_down;
    int note_dirty;
    int task_add_mode;
    int files_preview;
    char initial_directory[192];
    char notes_path[256];
    char tasks_path[256];
    char notes[DE_NOTE_SIZE];
    size_t notes_length;
    char note_status[48];
    struct de_task tasks[DE_MAX_TASKS];
    size_t task_count;
    char task_input[80];
    size_t task_input_length;
    char task_status[48];
    char terminal_lines[DE_TERM_LINES][DE_TERM_LINE_SIZE];
    size_t terminal_line_count;
    char terminal_input[DE_TERM_LINE_SIZE];
    size_t terminal_input_length;
    char files_directory[192];
    char file_names[DE_MAX_FILES][DE_FILE_NAME_SIZE];
    uint8_t file_is_directory[DE_MAX_FILES];
    size_t file_count;
    char preview_name[DE_FILE_NAME_SIZE];
    char preview[DE_PREVIEW_SIZE];
};
static const char keymap[128] = {
    [2]='1',[3]='2',[4]='3',[5]='4',[6]='5',[7]='6',[8]='7',[9]='8',[10]='9',[11]='0',
    [12]='-',[13]='=',[14]='\b',[15]='\t',[16]='q',[17]='w',[18]='e',[19]='r',[20]='t',
    [21]='y',[22]='u',[23]='i',[24]='o',[25]='p',[26]='[',[27]=']',[28]='\n',[30]='a',
    [31]='s',[32]='d',[33]='f',[34]='g',[35]='h',[36]='j',[37]='k',[38]='l',[39]=';',
    [40]='\'',[41]='`',[43]='\\',[44]='z',[45]='x',[46]='c',[47]='v',[48]='b',[49]='n',
    [50]='m',[51]=',',[52]='.',[53]='/',[57]=' '
};
static const char shifted_keymap[128] = {
    [2]='!',[3]='@',[4]='#',[5]='$',[6]='%',[7]='^',[8]='&',[9]='*',[10]='(',[11]=')',
    [12]='_',[13]='+',[16]='Q',[17]='W',[18]='E',[19]='R',[20]='T',[21]='Y',[22]='U',
    [23]='I',[24]='O',[25]='P',[26]='{',[27]='}',[30]='A',[31]='S',[32]='D',[33]='F',
    [34]='G',[35]='H',[36]='J',[37]='K',[38]='L',[39]=':',[40]='"',[41]='~',[43]='|',
    [44]='Z',[45]='X',[46]='C',[47]='V',[48]='B',[49]='N',[50]='M',[51]='<',[52]='>',[53]='?'
};
static size_t text_length(const char *text) {
    size_t length = 0;
    if (!text) return 0;
    while (text[length]) ++length;
    return length;
}
static void text_copy(char *destination, size_t capacity, const char *source) {
    if (!capacity) return;
    size_t index = 0;
    if (source) while (source[index] && index + 1 < capacity) {
        destination[index] = source[index];
        ++index;
    }
    destination[index] = 0;
}
static void text_append(char *destination, size_t capacity, const char *source) {
    size_t used = text_length(destination);
    if (used >= capacity) return;
    text_copy(destination + used, capacity - used, source);
}
static void make_user_path(char *path, size_t capacity, const char *directory, const char *name) {
    text_copy(path, capacity, directory);
    if (text_length(path) > 1) text_append(path, capacity, "/");
    text_append(path, capacity, name);
}
static int write_all(int descriptor, const char *data, size_t length) {
    size_t written = 0;
    while (written < length) {
        ssize_t amount = write(descriptor, data + written, length - written);
        if (amount <= 0) return -1;
        written += (size_t)amount;
    }
    return 0;
}
static int write_file(const char *path, const char *data, size_t length) {
    int descriptor = open(path, O_CREAT | O_WRONLY | O_TRUNC, 0644);
    if (descriptor < 0) return -1;
    int result = write_all(descriptor, data, length);
    close(descriptor);
    return result;
}
static char *trim_text(char *text) {
    while (*text == ' ' || *text == '\t') ++text;
    size_t length = text_length(text);
    while (length && (text[length - 1] == ' ' || text[length - 1] == '\t' || text[length - 1] == '\r')) text[--length] = 0;
    return text;
}
static int has_desktop_suffix(const char *name) {
    size_t length = text_length(name);
    return length > 8 && strcmp(name + length - 8, ".desktop") == 0;
}
static int internal_app_from_name(const char *name) {
    if (strcmp(name, "terminal") == 0) return DE_APP_TERM;
    if (strcmp(name, "notes") == 0) return DE_APP_NOTES;
    if (strcmp(name, "tasks") == 0) return DE_APP_TASKS;
    if (strcmp(name, "files") == 0) return DE_APP_FILES;
    return DE_APP_NONE;
}
static int load_launcher_file(struct de_state *state, const char *filename) {
    if (state->launcher_count >= DE_MAX_LAUNCHERS || !has_desktop_suffix(filename)) return -1;
    char path[192];
    make_user_path(path, sizeof(path), "/usr/share/applications", filename);
    int descriptor = open(path, O_RDONLY, 0);
    if (descriptor < 0) return -1;
    char content[2048];
    size_t length = 0;
    while (length + 1 < sizeof(content)) {
        ssize_t amount = read(descriptor, content + length, sizeof(content) - length - 1);
        if (amount <= 0) break;
        length += (size_t)amount;
    }
    close(descriptor);
    content[length] = 0;
    char type[32] = {0};
    char name[DE_LAUNCHER_NAME_SIZE] = {0};
    char exec_line[DE_LAUNCHER_EXEC_SIZE] = {0};
    char internal[32] = {0};
    int in_entry_section = 0;
    int hidden = 0;
    int no_display = 0;
    size_t position = 0;
    while (position < length) {
        size_t end = position;
        while (end < length && content[end] != '\n') ++end;
        if (end < sizeof(content)) content[end] = 0;
        char *line = trim_text(content + position);
        position = end + 1;
        if (!*line || *line == '#') continue;
        if (*line == '[') {
            in_entry_section = strcmp(line, "[Desktop Entry]") == 0;
            continue;
        }
        if (!in_entry_section) continue;
        char *separator = strchr(line, '=');
        if (!separator) continue;
        *separator = 0;
        char *key = trim_text(line);
        char *value = trim_text(separator + 1);
        if (strcmp(key, "Type") == 0) text_copy(type, sizeof(type), value);
        else if (strcmp(key, "Name") == 0) text_copy(name, sizeof(name), value);
        else if (strcmp(key, "Exec") == 0) text_copy(exec_line, sizeof(exec_line), value);
        else if (strcmp(key, "X-Orion-Internal") == 0) text_copy(internal, sizeof(internal), value);
        else if (strcmp(key, "Hidden") == 0 && strcmp(value, "true") == 0) hidden = 1;
        else if (strcmp(key, "NoDisplay") == 0 && strcmp(value, "true") == 0) no_display = 1;
    }
    if (hidden || no_display || strcmp(type, "Application") != 0 || !name[0] || !exec_line[0]) return -1;
    struct de_launcher *launcher = &state->launchers[state->launcher_count++];
    text_copy(launcher->name, sizeof(launcher->name), name);
    text_copy(launcher->exec, sizeof(launcher->exec), exec_line);
    text_copy(launcher->file, sizeof(launcher->file), path);
    launcher->internal_app = internal_app_from_name(internal);
    return 0;
}
static void load_launchers(struct de_state *state) {
    state->launcher_count = 0;
    int descriptor = open("/usr/share/applications", O_RDONLY, 0);
    if (descriptor < 0) return;
    char buffer[1024];
    ssize_t amount;
    while (state->launcher_count < DE_MAX_LAUNCHERS && (amount = getdents64(descriptor, buffer, sizeof(buffer))) > 0) {
        size_t position = 0;
        while (position < (size_t)amount && state->launcher_count < DE_MAX_LAUNCHERS) {
            struct linux_dirent64 *entry = (struct linux_dirent64 *)(buffer + position);
            if (!entry->d_reclen || position + entry->d_reclen > (size_t)amount) break;
            if (entry->d_type != DT_DIR && has_desktop_suffix(entry->d_name)) (void)load_launcher_file(state, entry->d_name);
            position += entry->d_reclen;
        }
    }
    close(descriptor);
    for (size_t index = 1; index < state->launcher_count; ++index) {
        struct de_launcher current = state->launchers[index];
        size_t place = index;
        while (place && strcmp(state->launchers[place - 1].name, current.name) > 0) {
            state->launchers[place] = state->launchers[place - 1];
            --place;
        }
        state->launchers[place] = current;
    }
}
static int launcher_exec_arguments(const struct de_launcher *launcher, char output[DE_EXEC_ARGUMENT_MAX][DE_EXEC_ARGUMENT_SIZE], size_t *argument_count) {
    const char *source = launcher->exec;
    size_t count = 0;
    while (*source) {
        while (*source == ' ' || *source == '\t' || *source == '\r' || *source == '\n') ++source;
        if (!*source) break;
        if (count >= DE_EXEC_ARGUMENT_MAX) return -1;
        char raw[DE_EXEC_ARGUMENT_SIZE];
        size_t raw_length = 0;
        int quoted = 0;
        int escaped = 0;
        int started = 0;
        while (*source) {
            char character = *source;
            if (escaped) {
                if (raw_length + 1 >= sizeof(raw)) return -1;
                raw[raw_length++] = character;
                escaped = 0;
                started = 1;
                ++source;
            } else if (character == '\\') {
                escaped = 1;
                ++source;
            } else if (character == '"') {
                quoted = !quoted;
                started = 1;
                ++source;
            } else if (!quoted && (character == ' ' || character == '\t' || character == '\r' || character == '\n')) {
                break;
            } else {
                if (raw_length + 1 >= sizeof(raw)) return -1;
                raw[raw_length++] = character;
                started = 1;
                ++source;
            }
        }
        if (quoted || escaped || !started) return -1;
        raw[raw_length] = 0;
        size_t output_length = 0;
        for (size_t index = 0; index < raw_length; ++index) {
            if (raw[index] != '%') {
                if (output_length + 1 >= DE_EXEC_ARGUMENT_SIZE) return -1;
                output[count][output_length++] = raw[index];
                continue;
            }
            if (++index >= raw_length) return -1;
            const char *replacement = NULL;
            if (raw[index] == '%') replacement = "%";
            else if (raw[index] == 'c') replacement = launcher->name;
            else if (raw[index] == 'k') replacement = launcher->file;
            else if (raw[index] == 'f' || raw[index] == 'F' || raw[index] == 'u' || raw[index] == 'U' || raw[index] == 'i') continue;
            else continue;
            size_t replacement_length = text_length(replacement);
            if (output_length + replacement_length >= DE_EXEC_ARGUMENT_SIZE) return -1;
            memcpy(output[count] + output_length, replacement, replacement_length);
            output_length += replacement_length;
        }
        if (output_length || !raw_length) {
            output[count][output_length] = 0;
            ++count;
        }
        while (*source == ' ' || *source == '\t' || *source == '\r' || *source == '\n') ++source;
    }
    if (!count || !output[0][0]) return -1;
    *argument_count = count;
    return 0;
}
static void terminal_add_line(struct de_state *state, const char *line) {
    if (state->terminal_line_count == DE_TERM_LINES) {
        for (size_t index = 1; index < DE_TERM_LINES; ++index)
            memcpy(state->terminal_lines[index - 1], state->terminal_lines[index], sizeof(state->terminal_lines[0]));
        state->terminal_line_count = DE_TERM_LINES - 1;
    }
    text_copy(state->terminal_lines[state->terminal_line_count], DE_TERM_LINE_SIZE, line);
    ++state->terminal_line_count;
}
static void terminal_add_text(struct de_state *state, const char *text) {
    char line[DE_TERM_LINE_SIZE];
    size_t used = 0;
    while (*text) {
        if (*text == '\n' || used + 1 == sizeof(line)) {
            line[used] = 0;
            terminal_add_line(state, line);
            used = 0;
            if (*text == '\n') {
                ++text;
                continue;
            }
        }
        line[used++] = *text++;
    }
    if (used) {
        line[used] = 0;
        terminal_add_line(state, line);
    }
}
static void terminal_add_file(struct de_state *state, const char *path) {
    int descriptor = open(path, O_RDONLY, 0);
    if (descriptor < 0) {
        terminal_add_text(state, "cannot open file");
        return;
    }
    char buffer[256];
    char line[DE_TERM_LINE_SIZE];
    size_t used = 0;
    for (;;) {
        ssize_t amount = read(descriptor, buffer, sizeof(buffer));
        if (amount <= 0) break;
        for (ssize_t index = 0; index < amount; ++index) {
            char character = buffer[index];
            if (character == '\n') {
                line[used] = 0;
                terminal_add_line(state, line);
                used = 0;
            } else if (used + 1 < sizeof(line)) {
                line[used++] = character;
            }
        }
    }
    if (used) {
        line[used] = 0;
        terminal_add_line(state, line);
    }
    close(descriptor);
}
static void terminal_list_directory(struct de_state *state, const char *path) {
    int descriptor = open(path, O_RDONLY, 0);
    if (descriptor < 0) {
        terminal_add_text(state, "cannot open directory");
        return;
    }
    char buffer[1024];
    ssize_t amount;
    while ((amount = getdents64(descriptor, buffer, sizeof(buffer))) > 0) {
        size_t position = 0;
        while (position < (size_t)amount) {
            struct linux_dirent64 *entry = (struct linux_dirent64 *)(buffer + position);
            if (!entry->d_reclen || position + entry->d_reclen > (size_t)amount) break;
            if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0) {
                char line[DE_TERM_LINE_SIZE];
                text_copy(line, sizeof(line), entry->d_name);
                if (entry->d_type == DT_DIR) text_append(line, sizeof(line), "/");
                terminal_add_line(state, line);
            }
            position += entry->d_reclen;
        }
    }
    close(descriptor);
    if (!state->terminal_line_count) terminal_add_text(state, "directory is empty");
}
static void terminal_execute(struct de_state *state) {
    char command[DE_TERM_LINE_SIZE];
    text_copy(command, sizeof(command), state->terminal_input);
    if (!command[0]) return;
    char echo_line[DE_TERM_LINE_SIZE];
    text_copy(echo_line, sizeof(echo_line), "$ ");
    text_append(echo_line, sizeof(echo_line), command);
    terminal_add_line(state, echo_line);
    if (strcmp(command, "help") == 0) {
        terminal_add_text(state, "Commands: help, clear, pwd, ls [path], cat <file>, echo <text>");
    } else if (strcmp(command, "clear") == 0) {
        state->terminal_line_count = 0;
    } else if (strcmp(command, "pwd") == 0) {
        char path[192];
        if (getcwd(path, sizeof(path))) terminal_add_text(state, path);
        else terminal_add_text(state, "cannot read current directory");
    } else if (strcmp(command, "ls") == 0) {
        terminal_list_directory(state, ".");
    } else if (strncmp(command, "ls ", 3) == 0) {
        terminal_list_directory(state, command + 3);
    } else if (strncmp(command, "cat ", 4) == 0) {
        terminal_add_file(state, command + 4);
    } else if (strncmp(command, "echo ", 5) == 0) {
        terminal_add_text(state, command + 5);
    } else if (strcmp(command, "echo") == 0) {
        terminal_add_line(state, "");
    } else {
        terminal_add_text(state, "command not found; type help");
    }
    state->terminal_input_length = 0;
    state->terminal_input[0] = 0;
}
static void notes_load(struct de_state *state) {
    int descriptor = open(state->notes_path, O_RDONLY, 0);
    if (descriptor < 0) return;
    ssize_t amount = read(descriptor, state->notes, sizeof(state->notes) - 1);
    close(descriptor);
    if (amount > 0) {
        state->notes_length = (size_t)amount;
        state->notes[state->notes_length] = 0;
    }
}
static void notes_save(struct de_state *state) {
    if (write_file(state->notes_path, state->notes, state->notes_length) == 0) {
        state->note_dirty = 0;
        text_copy(state->note_status, sizeof(state->note_status), "Saved");
    } else {
        text_copy(state->note_status, sizeof(state->note_status), "Save failed");
    }
}
static void tasks_load(struct de_state *state) {
    int descriptor = open(state->tasks_path, O_RDONLY, 0);
    if (descriptor < 0) return;
    char buffer[2048];
    ssize_t amount = read(descriptor, buffer, sizeof(buffer) - 1);
    close(descriptor);
    if (amount <= 0) return;
    buffer[amount] = 0;
    size_t position = 0;
    while (position < (size_t)amount && state->task_count < DE_MAX_TASKS) {
        size_t end = position;
        while (end < (size_t)amount && buffer[end] != '\n') ++end;
        if (end > position + 1 && buffer[position + 1] == '|') {
            struct de_task *task = &state->tasks[state->task_count++];
            task->done = buffer[position] == '1';
            size_t length = end - position - 2;
            if (length >= sizeof(task->text)) length = sizeof(task->text) - 1;
            memcpy(task->text, buffer + position + 2, length);
            task->text[length] = 0;
        }
        position = end + 1;
    }
}
static void tasks_save(struct de_state *state) {
    int descriptor = open(state->tasks_path, O_CREAT | O_WRONLY | O_TRUNC, 0644);
    if (descriptor < 0) {
        text_copy(state->task_status, sizeof(state->task_status), "Save failed");
        return;
    }
    int result = 0;
    for (size_t index = 0; index < state->task_count; ++index) {
        char record[84];
        record[0] = state->tasks[index].done ? '1' : '0';
        record[1] = '|';
        text_copy(record + 2, sizeof(record) - 2, state->tasks[index].text);
        size_t length = text_length(record);
        if (length + 1 < sizeof(record)) record[length++] = '\n';
        if (write_all(descriptor, record, length) != 0) result = -1;
    }
    close(descriptor);
    text_copy(state->task_status, sizeof(state->task_status), result == 0 ? "Saved" : "Save failed");
}
static void files_refresh(struct de_state *state) {
    state->file_count = 0;
    state->files_preview = 0;
    state->preview[0] = 0;
    state->preview_name[0] = 0;
    if (!getcwd(state->files_directory, sizeof(state->files_directory))) text_copy(state->files_directory, sizeof(state->files_directory), "/");
    int descriptor = open(".", O_RDONLY, 0);
    if (descriptor < 0) return;
    char buffer[1024];
    ssize_t amount;
    while ((amount = getdents64(descriptor, buffer, sizeof(buffer))) > 0 && state->file_count < DE_MAX_FILES) {
        size_t position = 0;
        while (position < (size_t)amount && state->file_count < DE_MAX_FILES) {
            struct linux_dirent64 *entry = (struct linux_dirent64 *)(buffer + position);
            if (!entry->d_reclen || position + entry->d_reclen > (size_t)amount) break;
            if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0) {
                size_t index = state->file_count++;
                text_copy(state->file_names[index], sizeof(state->file_names[index]), entry->d_name);
                state->file_is_directory[index] = entry->d_type == DT_DIR;
            }
            position += entry->d_reclen;
        }
    }
    close(descriptor);
}
static void files_open_preview(struct de_state *state, const char *name) {
    int descriptor = open(name, O_RDONLY, 0);
    if (descriptor < 0) return;
    ssize_t amount = read(descriptor, state->preview, sizeof(state->preview) - 1);
    close(descriptor);
    if (amount < 0) amount = 0;
    state->preview[amount] = 0;
    text_copy(state->preview_name, sizeof(state->preview_name), name);
    state->files_preview = 1;
}
static void desktop_open_launcher(struct de_state *state, size_t index) {
    if (index >= state->launcher_count) return;
    struct de_launcher *launcher = &state->launchers[index];
    state->menu_selected = index;
    state->menu_status[0] = 0;
    if (launcher->internal_app) {
        state->active_app = launcher->internal_app;
        state->menu_open = 0;
        if (state->active_app == DE_APP_FILES) files_refresh(state);
        return;
    }
    char exec_arguments[DE_EXEC_ARGUMENT_MAX][DE_EXEC_ARGUMENT_SIZE];
    size_t argument_count = 0;
    if (launcher_exec_arguments(launcher, exec_arguments, &argument_count) != 0) {
        text_copy(state->menu_status, sizeof(state->menu_status), "Invalid Exec command");
        return;
    }
    if (exec_arguments[0][0] != '/') {
        if (strchr(exec_arguments[0], '/')) {
            char command[DE_EXEC_ARGUMENT_SIZE];
            text_copy(command, sizeof(command), exec_arguments[0]);
            text_copy(exec_arguments[0], sizeof(exec_arguments[0]), command);
        } else {
            char command[DE_EXEC_ARGUMENT_SIZE];
            text_copy(command, sizeof(command), "/bin/");
            text_append(command, sizeof(command), exec_arguments[0]);
            text_copy(exec_arguments[0], sizeof(exec_arguments[0]), command);
        }
    }
    char *arguments[DE_EXEC_ARGUMENT_MAX + 2];
    for (size_t argument = 0; argument < argument_count; ++argument) arguments[argument] = exec_arguments[argument];
    if (state->gui_marker[0] && argument_count < DE_EXEC_ARGUMENT_MAX + 1) arguments[argument_count++] = state->gui_marker;
    arguments[argument_count] = NULL;
    if (orion_gui_set_restart(&state->gui, 1) != 0) {
        text_copy(state->menu_status, sizeof(state->menu_status), "Cannot launch application");
        return;
    }
    state->menu_open = 0;
    if (execve(exec_arguments[0], arguments, NULL) != 0) {
        (void)orion_gui_set_restart(&state->gui, 0);
        state->menu_open = 1;
        text_copy(state->menu_status, sizeof(state->menu_status), "Cannot launch application");
    }
}
static void get_menu_layout(struct de_state *state, int32_t *menu_y, uint32_t *menu_height, size_t *visible, int32_t *list_y) {
    uint32_t screen_height = state->gui.window_height;
    uint32_t available = screen_height > 42 ? screen_height - 42 : screen_height;
    size_t rows = available > 82 ? (available - 82) / 34 : 1;
    if (!rows) rows = 1;
    if (state->launcher_count && rows > state->launcher_count) rows = state->launcher_count;
    if (!state->launcher_count) rows = 1;
    uint32_t height = 82 + (uint32_t)rows * 34;
    uint32_t maximum = screen_height > 34 ? screen_height - 34 : screen_height;
    if (height > maximum) {
        height = maximum;
        rows = height > 82 ? (height - 82) / 34 : 1;
        if (!rows) rows = 1;
    }
    *menu_height = height;
    *visible = rows;
    *menu_y = screen_height > 34 + height ? (int32_t)(screen_height - 34 - height) : 0;
    *list_y = *menu_y + 39;
}
static void keep_menu_selection_visible(struct de_state *state, size_t visible) {
    if (!visible) visible = 1;
    if (state->menu_selected < state->menu_scroll) state->menu_scroll = state->menu_selected;
    else if (state->menu_selected >= state->menu_scroll + visible) state->menu_scroll = state->menu_selected - visible + 1;
    if (state->launcher_count && state->menu_scroll + visible > state->launcher_count)
        state->menu_scroll = state->launcher_count > visible ? state->launcher_count - visible : 0;
}
static const char *app_title(int app) {
    if (app == DE_APP_TERM) return "Terminal";
    if (app == DE_APP_NOTES) return "Notes";
    if (app == DE_APP_TASKS) return "Tasks";
    if (app == DE_APP_FILES) return "Files";
    return "Orion Desktop";
}
static void draw_button(struct orion_gui_context *gui, int32_t x, int32_t y, uint32_t width, uint32_t height,
                        const char *label, int active, uint32_t color) {
    orion_gui_fill_rect(gui, x, y, width, height, active ? DE_COLOR_ACCENT_DARK : color);
    orion_gui_draw_rect(gui, x, y, width, height, active ? DE_COLOR_ACCENT : DE_COLOR_BORDER);
    orion_gui_draw_bitmap_text(gui, x + 8, y + (int32_t)(height > 16 ? (height - 16) / 2 : 0), label, DE_COLOR_TEXT, 1);
}
static void draw_multiline(struct orion_gui_context *gui, int32_t x, int32_t y, uint32_t width, uint32_t height,
                           const char *text, uint32_t color) {
    if (width < 8 || height < 16) return;
    size_t columns = width / 8;
    size_t rows = height / 18;
    if (!columns || !rows) return;
    char line[160];
    size_t column = 0;
    size_t row = 0;
    while (*text && row < rows) {
        char character = *text++;
        if (character == '\r') continue;
        if (character == '\n' || column == columns || column + 1 == sizeof(line)) {
            line[column] = 0;
            orion_gui_draw_bitmap_text(gui, x, y + (int32_t)(row * 18), line, color, 1);
            ++row;
            column = 0;
            if (character == '\n') continue;
        }
        line[column++] = character;
    }
    if (row < rows && column) {
        line[column] = 0;
        orion_gui_draw_bitmap_text(gui, x, y + (int32_t)(row * 18), line, color, 1);
    }
}
static void get_window_rect(struct de_state *state, int32_t *x, int32_t *y, uint32_t *width, uint32_t *height) {
    uint32_t screen_width = state->gui.window_width;
    uint32_t screen_height = state->gui.window_height;
    int32_t margin_x = screen_width > 420 ? 32 : 12;
    int32_t top = 12;
    *x = margin_x;
    *y = top;
    *width = screen_width > (uint32_t)(margin_x * 2) ? screen_width - (uint32_t)(margin_x * 2) : screen_width;
    *height = screen_height > (uint32_t)(top + 44) ? screen_height - (uint32_t)(top + 44) : screen_height;
}
static void draw_app_window(struct de_state *state) {
    struct orion_gui_context *gui = &state->gui;
    int32_t x, y;
    uint32_t width, height;
    get_window_rect(state, &x, &y, &width, &height);
    orion_gui_fill_rect(gui, x + 4, y + 5, width, height, 0x00080D12);
    orion_gui_fill_rect(gui, x, y, width, height, DE_COLOR_WINDOW);
    orion_gui_draw_rect(gui, x, y, width, height, DE_COLOR_BORDER);
    uint32_t title_height = height > 34 ? 30 : 20;
    orion_gui_fill_rect(gui, x + 1, y + 1, width - 2, title_height, DE_COLOR_TITLE);
    orion_gui_draw_bitmap_text(gui, x + 12, y + (int32_t)(title_height - 16) / 2, app_title(state->active_app), DE_COLOR_TEXT, 1);
    int32_t control_x = x + (int32_t)width - 60;
    draw_button(gui, control_x, y + 5, 22, title_height - 10, "_", 0, DE_COLOR_PANEL_LIGHT);
    draw_button(gui, control_x + 27, y + 5, 22, title_height - 10, "X", 0, DE_COLOR_RED);
    int32_t content_x = x + 12;
    int32_t content_y = y + (int32_t)title_height + 12;
    uint32_t content_width = width > 24 ? width - 24 : width;
    uint32_t content_height = height > title_height + 24 ? height - title_height - 24 : height;
    orion_gui_fill_rect(gui, content_x, content_y, content_width, content_height, 0x0010171E);
    if (state->active_app == DE_APP_TERM) {
        orion_gui_draw_bitmap_text(gui, content_x + 12, content_y + 10, "ORION TERMINAL  |  help for commands", DE_COLOR_MUTED, 1);
        size_t visible = content_height > 52 ? (content_height - 52) / 18 : 1;
        if (visible > DE_TERM_LINES) visible = DE_TERM_LINES;
        size_t first = state->terminal_line_count > visible ? state->terminal_line_count - visible : 0;
        int32_t line_y = content_y + 34;
        for (size_t index = first; index < state->terminal_line_count; ++index) {
            orion_gui_draw_bitmap_text(gui, content_x + 12, line_y, state->terminal_lines[index], DE_COLOR_TEXT, 1);
            line_y += 18;
        }
        int32_t prompt_y = content_y + (int32_t)content_height - 24;
        orion_gui_fill_rect(gui, content_x + 1, prompt_y - 4, content_width - 2, 22, DE_COLOR_PANEL);
        orion_gui_draw_bitmap_text(gui, content_x + 10, prompt_y, ">", DE_COLOR_GREEN, 1);
        orion_gui_draw_bitmap_text(gui, content_x + 26, prompt_y, state->terminal_input, DE_COLOR_TEXT, 1);
        orion_gui_fill_rect(gui, content_x + 26 + (int32_t)(state->terminal_input_length * 8), prompt_y + 14, 7, 1, DE_COLOR_ACCENT);
    } else if (state->active_app == DE_APP_NOTES) {
        int32_t toolbar_y = content_y + 8;
        draw_button(gui, content_x + 8, toolbar_y, 72, 26, "Save", 0, DE_COLOR_PANEL_LIGHT);
        draw_button(gui, content_x + 88, toolbar_y, 76, 26, "Clear", 0, DE_COLOR_PANEL_LIGHT);
        orion_gui_draw_bitmap_text(gui, content_x + 176, toolbar_y + 5, state->note_dirty ? "Unsaved" : state->note_status, state->note_dirty ? DE_COLOR_ACCENT : DE_COLOR_MUTED, 1);
        orion_gui_draw_bitmap_text(gui, content_x + 8, toolbar_y + 34, state->notes_path, DE_COLOR_MUTED, 1);
        int32_t text_y = toolbar_y + 56;
        uint32_t text_height = content_height > 70 ? content_height - 70 : content_height;
        draw_multiline(gui, content_x + 10, text_y, content_width - 20, text_height, state->notes, DE_COLOR_TEXT);
        if (state->note_dirty) orion_gui_draw_bitmap_text(gui, content_x + 10, content_y + (int32_t)content_height - 22, "Ctrl+S to save", DE_COLOR_ACCENT, 1);
    } else if (state->active_app == DE_APP_TASKS) {
        int32_t toolbar_y = content_y + 8;
        draw_button(gui, content_x + 8, toolbar_y, 84, 26, "Add task", state->task_add_mode, DE_COLOR_PANEL_LIGHT);
        draw_button(gui, content_x + 100, toolbar_y, 68, 26, "Save", 0, DE_COLOR_PANEL_LIGHT);
        orion_gui_draw_bitmap_text(gui, content_x + 182, toolbar_y + 5, state->task_status, DE_COLOR_MUTED, 1);
        if (state->task_add_mode) {
            orion_gui_fill_rect(gui, content_x + 8, toolbar_y + 36, content_width - 16, 28, DE_COLOR_PANEL);
            orion_gui_draw_bitmap_text(gui, content_x + 16, toolbar_y + 42, "New:", DE_COLOR_ACCENT, 1);
            orion_gui_draw_bitmap_text(gui, content_x + 58, toolbar_y + 42, state->task_input, DE_COLOR_TEXT, 1);
            orion_gui_draw_bitmap_text(gui, content_x + 8, toolbar_y + 68, "Press Enter to add", DE_COLOR_MUTED, 1);
        } else {
            orion_gui_draw_bitmap_text(gui, content_x + 8, toolbar_y + 38, "Click a task to toggle it. Press A to add.", DE_COLOR_MUTED, 1);
        }
        int32_t row_y = toolbar_y + (state->task_add_mode ? 96 : 68);
        for (size_t index = 0; index < state->task_count; ++index) {
            if ((uint32_t)(row_y + 22) > content_y + content_height) break;
            orion_gui_fill_rect(gui, content_x + 8, row_y, content_width - 16, 22, index & 1 ? DE_COLOR_WINDOW : DE_COLOR_PANEL);
            orion_gui_draw_rect(gui, content_x + 8, row_y, content_width - 16, 22, DE_COLOR_BORDER);
            orion_gui_draw_bitmap_text(gui, content_x + 16, row_y + 3, state->tasks[index].done ? "[x]" : "[ ]", state->tasks[index].done ? DE_COLOR_GREEN : DE_COLOR_MUTED, 1);
            orion_gui_draw_bitmap_text(gui, content_x + 52, row_y + 3, state->tasks[index].text, state->tasks[index].done ? DE_COLOR_MUTED : DE_COLOR_TEXT, 1);
            row_y += 26;
        }
        if (!state->task_count && !state->task_add_mode) orion_gui_draw_bitmap_text(gui, content_x + 12, row_y + 6, "No tasks yet", DE_COLOR_MUTED, 1);
    } else if (state->active_app == DE_APP_FILES) {
        int32_t toolbar_y = content_y + 8;
        draw_button(gui, content_x + 8, toolbar_y, 56, 26, "Up", 0, DE_COLOR_PANEL_LIGHT);
        draw_button(gui, content_x + 72, toolbar_y, 76, 26, "Refresh", 0, DE_COLOR_PANEL_LIGHT);
        orion_gui_draw_bitmap_text(gui, content_x + 160, toolbar_y + 5, state->files_directory, DE_COLOR_MUTED, 1);
        if (state->files_preview) {
            orion_gui_fill_rect(gui, content_x + 8, toolbar_y + 38, content_width - 16, content_height - 50, DE_COLOR_PANEL);
            orion_gui_draw_bitmap_text(gui, content_x + 18, toolbar_y + 48, state->preview_name, DE_COLOR_ACCENT, 1);
            draw_button(gui, content_x + (int32_t)content_width - 54, toolbar_y + 42, 36, 24, "Back", 0, DE_COLOR_PANEL_LIGHT);
            draw_multiline(gui, content_x + 18, toolbar_y + 78, content_width - 36, content_height > 96 ? content_height - 100 : content_height, state->preview, DE_COLOR_TEXT);
        } else {
            int32_t row_y = toolbar_y + 38;
            for (size_t index = 0; index < state->file_count; ++index) {
                if ((uint32_t)(row_y + 22) > content_y + content_height) break;
                orion_gui_fill_rect(gui, content_x + 8, row_y, content_width - 16, 22, index & 1 ? DE_COLOR_WINDOW : DE_COLOR_PANEL);
                const char *prefix = state->file_is_directory[index] ? "[DIR] " : "[FILE] ";
                orion_gui_draw_bitmap_text(gui, content_x + 16, row_y + 3, prefix, state->file_is_directory[index] ? DE_COLOR_ACCENT : DE_COLOR_MUTED, 1);
                orion_gui_draw_bitmap_text(gui, content_x + 72, row_y + 3, state->file_names[index], DE_COLOR_TEXT, 1);
                row_y += 26;
            }
            if (!state->file_count) orion_gui_draw_bitmap_text(gui, content_x + 12, row_y + 6, "This directory is empty", DE_COLOR_MUTED, 1);
        }
    }
}
static void draw_start_menu(struct de_state *state) {
    if (!state->menu_open) return;
    struct orion_gui_context *gui = &state->gui;
    int32_t x = 8;
    int32_t y;
    int32_t list_y;
    uint32_t menu_height;
    size_t visible;
    get_menu_layout(state, &y, &menu_height, &visible, &list_y);
    keep_menu_selection_visible(state, visible);
    orion_gui_fill_rect(gui, x + 4, y + 4, 224, menu_height, 0x00080D12);
    orion_gui_fill_rect(gui, x, y, 224, menu_height, DE_COLOR_PANEL);
    orion_gui_draw_rect(gui, x, y, 224, menu_height, DE_COLOR_BORDER);
    orion_gui_fill_rect(gui, x + 1, y + 1, 222, 32, DE_COLOR_TITLE);
    orion_gui_draw_bitmap_text(gui, x + 12, y + 9, "ORION APPLICATIONS", DE_COLOR_TEXT, 1);
    draw_button(gui, x + 176, y + 5, 19, 22, "^", 0, DE_COLOR_PANEL_LIGHT);
    draw_button(gui, x + 198, y + 5, 19, 22, "v", 0, DE_COLOR_PANEL_LIGHT);
    if (!state->launcher_count) {
        orion_gui_draw_bitmap_text(gui, x + 20, list_y + 7, "No applications found", DE_COLOR_MUTED, 1);
    }
    for (size_t row = 0; row < visible && state->menu_scroll + row < state->launcher_count; ++row) {
        size_t index = state->menu_scroll + row;
        int32_t row_y = list_y + (int32_t)(row * 34);
        orion_gui_fill_rect(gui, x + 8, row_y, 208, 30, state->menu_selected == index ? DE_COLOR_ACCENT_DARK : DE_COLOR_PANEL_LIGHT);
        orion_gui_draw_bitmap_text(gui, x + 20, row_y + 7, state->launchers[index].name, DE_COLOR_TEXT, 1);
    }
    int32_t footer_y = y + (int32_t)menu_height - 47;
    orion_gui_draw_line(gui, x + 8, footer_y, x + 216, footer_y, DE_COLOR_BORDER);
    if (state->menu_status[0]) orion_gui_draw_bitmap_text(gui, x + 12, footer_y + 7, state->menu_status, DE_COLOR_RED, 1);
    orion_gui_draw_bitmap_text(gui, x + 20, y + (int32_t)menu_height - 20, "Exit desktop", DE_COLOR_MUTED, 1);
}
static void draw_scene(struct de_state *state) {
    struct orion_gui_context *gui = &state->gui;
    orion_gui_clear(gui, DE_COLOR_BACKGROUND);
    if (state->active_app) draw_app_window(state);
    uint32_t taskbar_y = gui->window_height > 34 ? gui->window_height - 34 : 0;
    orion_gui_fill_rect(gui, 0, (int32_t)taskbar_y, gui->window_width, 34, DE_COLOR_PANEL);
    orion_gui_draw_line(gui, 0, (int32_t)taskbar_y, (int32_t)gui->window_width - 1, (int32_t)taskbar_y, DE_COLOR_BORDER);
    draw_button(gui, 8, (int32_t)taskbar_y + 4, 88, 26, "Start", state->menu_open, DE_COLOR_ACCENT_DARK);
    draw_start_menu(state);
}
static void get_content_rect(struct de_state *state, int32_t *x, int32_t *y, uint32_t *width, uint32_t *height) {
    int32_t window_x, window_y;
    uint32_t window_width, window_height;
    get_window_rect(state, &window_x, &window_y, &window_width, &window_height);
    uint32_t title_height = window_height > 34 ? 30 : 20;
    *x = window_x + 12;
    *y = window_y + (int32_t)title_height + 12;
    *width = window_width > 24 ? window_width - 24 : window_width;
    *height = window_height > title_height + 24 ? window_height - title_height - 24 : window_height;
}
static int present_app_content(struct de_state *state) {
    int32_t x, y;
    uint32_t width, height;
    get_content_rect(state, &x, &y, &width, &height);
    return orion_gui_present(&state->gui, x, y, width, height);
}
static int present_app_window(struct de_state *state) {
    struct orion_gui_context *gui = &state->gui;
    int32_t x, y;
    uint32_t width, height;
    get_window_rect(state, &x, &y, &width, &height);
    if (x < 0 || y < 0 || (uint32_t)x >= gui->window_width || (uint32_t)y >= gui->window_height) return 0;
    uint32_t available_width = gui->window_width - (uint32_t)x;
    uint32_t available_height = gui->window_height - (uint32_t)y;
    if (width > available_width) width = available_width;
    else if (available_width - width < 4) width = available_width;
    else width += 4;
    if (height > available_height) height = available_height;
    else if (available_height - height < 5) height = available_height;
    else height += 5;
    return orion_gui_present(gui, x, y, width, height);
}
static int present_menu_region(struct de_state *state) {
    int32_t menu_y, list_y;
    uint32_t menu_height;
    size_t visible;
    get_menu_layout(state, &menu_y, &menu_height, &visible, &list_y);
    (void)menu_height;
    (void)visible;
    (void)list_y;
    if (menu_y < 0 || (uint32_t)menu_y >= state->gui.window_height) return 0;
    uint32_t width = state->gui.window_width < 236 ? state->gui.window_width : 236;
    return orion_gui_present(&state->gui, 0, menu_y, width, state->gui.window_height - (uint32_t)menu_y);
}
static int point_in(int32_t px, int32_t py, int32_t x, int32_t y, uint32_t width, uint32_t height) {
    return px >= x && py >= y && (uint32_t)(px - x) < width && (uint32_t)(py - y) < height;
}
static void handle_click(struct de_state *state) {
    struct orion_gui_context *gui = &state->gui;
    int32_t px = gui->mouse_x;
    int32_t py = gui->mouse_y;
    uint32_t taskbar_y = gui->window_height > 34 ? gui->window_height - 34 : 0;
    if (point_in(px, py, 8, (int32_t)taskbar_y + 4, 88, 26)) {
        state->menu_open = !state->menu_open;
        return;
    }
    if (state->menu_open) {
        int32_t menu_y;
        int32_t list_y;
        uint32_t menu_height;
        size_t visible;
        get_menu_layout(state, &menu_y, &menu_height, &visible, &list_y);
        keep_menu_selection_visible(state, visible);
        if (point_in(px, py, 184, menu_y + 5, 19, 22)) {
            if (state->menu_scroll) --state->menu_scroll;
            if (state->menu_selected < state->menu_scroll) state->menu_selected = state->menu_scroll;
            return;
        }
        if (point_in(px, py, 206, menu_y + 5, 19, 22)) {
            if (state->launcher_count > visible && state->menu_scroll + visible < state->launcher_count) ++state->menu_scroll;
            if (state->menu_selected < state->menu_scroll) state->menu_selected = state->menu_scroll;
            return;
        }
        for (size_t row = 0; row < visible && state->menu_scroll + row < state->launcher_count; ++row) {
            int32_t row_y = list_y + (int32_t)(row * 34);
            if (point_in(px, py, 16, row_y, 208, 30)) {
                desktop_open_launcher(state, state->menu_scroll + row);
                return;
            }
        }
        if (point_in(px, py, 8, menu_y + (int32_t)menu_height - 29, 224, 26)) {
            (void)orion_gui_close(gui);
            state->active_app = DE_APP_NONE;
            return;
        }
        state->menu_open = 0;
    }
    if (!state->active_app) return;
    int32_t window_x, window_y;
    uint32_t window_width, window_height;
    get_window_rect(state, &window_x, &window_y, &window_width, &window_height);
    uint32_t title_height = window_height > 34 ? 30 : 20;
    int32_t control_x = window_x + (int32_t)window_width - 60;
    if (point_in(px, py, control_x, window_y + 5, 22, title_height - 10)) {
        state->active_app = DE_APP_NONE;
        return;
    }
    if (point_in(px, py, control_x + 27, window_y + 5, 22, title_height - 10)) {
        state->active_app = DE_APP_NONE;
        return;
    }
    int32_t content_x, content_y;
    uint32_t content_width, content_height;
    get_content_rect(state, &content_x, &content_y, &content_width, &content_height);
    if (state->active_app == DE_APP_NOTES) {
        int32_t toolbar_y = content_y + 8;
        if (point_in(px, py, content_x + 8, toolbar_y, 72, 26)) notes_save(state);
        else if (point_in(px, py, content_x + 88, toolbar_y, 76, 26)) {
            state->notes_length = 0;
            state->notes[0] = 0;
            state->note_dirty = 1;
            text_copy(state->note_status, sizeof(state->note_status), "Cleared");
        }
    } else if (state->active_app == DE_APP_TASKS) {
        int32_t toolbar_y = content_y + 8;
        if (point_in(px, py, content_x + 8, toolbar_y, 84, 26)) {
            state->task_add_mode = !state->task_add_mode;
            state->task_input_length = 0;
            state->task_input[0] = 0;
        } else if (point_in(px, py, content_x + 100, toolbar_y, 68, 26)) tasks_save(state);
        else if (!state->task_add_mode) {
            int32_t row_y = toolbar_y + 68;
            for (size_t index = 0; index < state->task_count; ++index) {
                if ((uint32_t)(row_y + 22) > content_y + content_height) break;
                if (point_in(px, py, content_x + 8, row_y, content_width - 16, 22)) {
                    state->tasks[index].done = !state->tasks[index].done;
                    text_copy(state->task_status, sizeof(state->task_status), "Changed");
                    break;
                }
                row_y += 26;
            }
        }
    } else if (state->active_app == DE_APP_FILES) {
        int32_t toolbar_y = content_y + 8;
        if (state->files_preview && point_in(px, py, content_x + (int32_t)content_width - 54, toolbar_y + 42, 36, 24)) {
            state->files_preview = 0;
        } else if (!state->files_preview && point_in(px, py, content_x + 8, toolbar_y, 56, 26)) {
            if (chdir("..") == 0) files_refresh(state);
        } else if (!state->files_preview && point_in(px, py, content_x + 72, toolbar_y, 76, 26)) {
            files_refresh(state);
        } else if (!state->files_preview) {
            int32_t row_y = toolbar_y + 38;
            for (size_t index = 0; index < state->file_count; ++index) {
                if ((uint32_t)(row_y + 22) > content_y + content_height) break;
                if (point_in(px, py, content_x + 8, row_y, content_width - 16, 22)) {
                    if (state->file_is_directory[index]) {
                        if (chdir(state->file_names[index]) == 0) files_refresh(state);
                    } else {
                        files_open_preview(state, state->file_names[index]);
                    }
                    break;
                }
                row_y += 26;
            }
        }
    }
}
static char key_character(struct de_state *state, uint16_t code) {
    if (code >= 128) return 0;
    if (state->shift_down && shifted_keymap[code]) return shifted_keymap[code];
    return keymap[code];
}
static void append_note_character(struct de_state *state, char character) {
    if (state->notes_length + 1 >= sizeof(state->notes)) return;
    state->notes[state->notes_length++] = character;
    state->notes[state->notes_length] = 0;
    state->note_dirty = 1;
    state->note_status[0] = 0;
}
static void append_task_character(struct de_state *state, char character) {
    if (state->task_input_length + 1 >= sizeof(state->task_input)) return;
    state->task_input[state->task_input_length++] = character;
    state->task_input[state->task_input_length] = 0;
}
static void add_task(struct de_state *state) {
    if (!state->task_input_length || state->task_count == DE_MAX_TASKS) return;
    struct de_task *task = &state->tasks[state->task_count++];
    text_copy(task->text, sizeof(task->text), state->task_input);
    task->done = 0;
    state->task_input_length = 0;
    state->task_input[0] = 0;
    state->task_add_mode = 0;
    text_copy(state->task_status, sizeof(state->task_status), "Not saved");
}
static void handle_key(struct de_state *state, const struct orion_gui_event *event) {
    uint16_t code = event->code;
    if (code == 42 || code == 54) {
        state->shift_down = event->value != 0;
        return;
    }
    if (code == 29) {
        state->control_down = event->value != 0;
        return;
    }
    if (!event->value) return;
    if (code == 68) {
        state->menu_open = !state->menu_open;
        return;
    }
    if (code == 1) {
        if (state->menu_open) state->menu_open = 0;
        else if (state->active_app) state->active_app = DE_APP_NONE;
        else {
            (void)orion_gui_close(&state->gui);
            state->active_app = DE_APP_NONE;
        }
        return;
    }
    if (state->menu_open) {
        char character = key_character(state, code);
        int32_t menu_y;
        int32_t list_y;
        uint32_t menu_height;
        size_t visible;
        get_menu_layout(state, &menu_y, &menu_height, &visible, &list_y);
        (void)menu_y;
        (void)menu_height;
        (void)list_y;
        if (code == 0x148 && state->menu_selected) --state->menu_selected;
        else if (code == 0x150 && state->menu_selected + 1 < state->launcher_count) ++state->menu_selected;
        else if (code == 0x149) state->menu_selected = state->menu_selected > visible ? state->menu_selected - visible : 0;
        else if (code == 0x151 && state->launcher_count) {
            state->menu_selected += visible;
            if (state->menu_selected >= state->launcher_count) state->menu_selected = state->launcher_count - 1;
        } else if (code == 28 && state->launcher_count) desktop_open_launcher(state, state->menu_selected);
        else if (character >= '1' && character <= '9') {
            size_t index = (size_t)(character - '1');
            if (index < state->launcher_count) desktop_open_launcher(state, index);
        }
        keep_menu_selection_visible(state, visible);
        return;
    }
    if (state->active_app == DE_APP_TERM) {
        if (state->control_down && (code == 38 || code == 46)) {
            state->terminal_line_count = 0;
            state->terminal_input_length = 0;
            state->terminal_input[0] = 0;
            return;
        }
        if (code == 14) {
            if (state->terminal_input_length) state->terminal_input[--state->terminal_input_length] = 0;
        } else if (code == 28) terminal_execute(state);
        else {
            char character = key_character(state, code);
            if (character >= 32 && character <= 126 && state->terminal_input_length + 1 < sizeof(state->terminal_input)) {
                state->terminal_input[state->terminal_input_length++] = character;
                state->terminal_input[state->terminal_input_length] = 0;
            }
        }
    } else if (state->active_app == DE_APP_NOTES) {
        if (state->control_down && code == 31) {
            notes_save(state);
            return;
        }
        if (code == 14) {
            if (state->notes_length) {
                state->notes[--state->notes_length] = 0;
                state->note_dirty = 1;
            }
        } else if (code == 28) append_note_character(state, '\n');
        else {
            char character = key_character(state, code);
            if (character >= 32 && character <= 126) append_note_character(state, character);
        }
    } else if (state->active_app == DE_APP_TASKS) {
        if (state->task_add_mode) {
            if (code == 14) {
                if (state->task_input_length) state->task_input[--state->task_input_length] = 0;
            } else if (code == 28) add_task(state);
            else {
                char character = key_character(state, code);
                if (character >= 32 && character <= 126) append_task_character(state, character);
            }
        } else if (code == 30) {
            state->task_add_mode = 1;
            state->task_input_length = 0;
            state->task_input[0] = 0;
        }
    } else if (state->active_app == DE_APP_FILES && code == 14) {
        if (chdir("..") == 0) files_refresh(state);
    }
}
int main(int argc, char **argv) {
    struct de_state state;
    memset(&state, 0, sizeof(state));
    if (orion_gui_connect_from_args(&state.gui, argc, argv) != 0) {
        puts("orion-de: cannot connect to orion-gui");
        return 1;
    }
    for (int index = 1; index < argc; ++index) {
        if (strncmp(argv[index], "--orion-gui=", sizeof("--orion-gui=") - 1) == 0) {
            text_copy(state.gui_marker, sizeof(state.gui_marker), argv[index]);
            break;
        }
    }
    uint32_t width = state.gui.surface_width;
    uint32_t height = state.gui.surface_height;
    if (!width || !height || orion_gui_create_window(&state.gui, "Orion Desktop", width, height) != 0) {
        puts("orion-de: cannot create desktop window");
        (void)orion_gui_close(&state.gui);
        return 1;
    }
    if (!getcwd(state.initial_directory, sizeof(state.initial_directory))) text_copy(state.initial_directory, sizeof(state.initial_directory), "/");
    make_user_path(state.notes_path, sizeof(state.notes_path), state.initial_directory, "notes.txt");
    make_user_path(state.tasks_path, sizeof(state.tasks_path), state.initial_directory, "tasks.txt");
    text_copy(state.note_status, sizeof(state.note_status), "Ready");
    text_copy(state.task_status, sizeof(state.task_status), "Ready");
    notes_load(&state);
    tasks_load(&state);
    load_launchers(&state);
    terminal_add_text(&state, "Orion graphical terminal");
    terminal_add_text(&state, "Type help to see available commands.");
    files_refresh(&state);
    int redraw = 1;
    int redraw_full = 1;
    int redraw_window = 0;
    int redraw_menu = 0;
    int redraw_content = 0;
    while (state.gui.connected) {
        if (redraw) {
            draw_scene(&state);
            int result = 0;
            if (redraw_full) result = orion_gui_present(&state.gui, 0, 0, state.gui.window_width, state.gui.window_height);
            else {
                if (redraw_window) result = present_app_window(&state);
                if (!result && redraw_menu) result = present_menu_region(&state);
                if (!result && !redraw_window && !redraw_menu && redraw_content && state.active_app && !state.menu_open)
                    result = present_app_content(&state);
            }
            if (result != 0) break;
            redraw = 0;
            redraw_full = 0;
            redraw_window = 0;
            redraw_menu = 0;
            redraw_content = 0;
        }
        struct orion_gui_event event;
        int result;
        while ((result = orion_gui_poll_event(&state.gui, &event)) > 0) {
            int previous_app = state.active_app;
            int previous_menu = state.menu_open;
            int changed = 0;
            if (event.type == ORION_GUI_EVENT_MOUSE) {
                if (state.gui.click_pending) {
                    handle_click(&state);
                    changed = 1;
                }
            } else if (event.type == ORION_GUI_EVENT_KEY) {
                handle_key(&state, &event);
                if (event.value && event.code != 42 && event.code != 54 && event.code != 29) changed = 1;
            }
            if (changed) {
                int app_changed = state.active_app != previous_app;
                int menu_changed = state.menu_open != previous_menu;
                if (app_changed || menu_changed) {
                    redraw = 1;
                    if (app_changed && menu_changed) redraw_full = 1;
                    else if (app_changed) redraw_window = 1;
                    if (menu_changed) redraw_menu = 1;
                } else if (state.menu_open) {
                    redraw = 1;
                    redraw_menu = 1;
                } else if (state.active_app) {
                    redraw = 1;
                    redraw_content = 1;
                }
            }
        }
        sched_yield();
    }
    if (state.gui.connected) (void)orion_gui_close(&state.gui);
    return 0;
}
