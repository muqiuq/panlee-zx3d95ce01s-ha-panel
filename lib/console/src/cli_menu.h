#pragma once

// Numbered menu on top of the CLI: every entry asks its questions and builds one command line.
#include <string>
#include <vector>

namespace console {

struct MenuQuestion {
    const char* text;
    bool quoted = false;    // put into the command as a "quoted string"
    bool optional = false;  // otherwise an empty answer cancels
};

struct MenuItem {
    const char* label;
    const char* command;  // %1, %2, ... are replaced by the answers
    std::vector<MenuQuestion> questions;
};

class Menu {
public:
    explicit Menu(std::vector<MenuItem> items) : items_(std::move(items)) {}

    void open();
    void close();
    bool active() const { return active_; }
    // Back to the list, if a question is open; otherwise closes the menu.
    void cancel();

    std::string prompt() const;
    // The list of entries.
    std::string text() const;

    enum class Action { None, ShowList, Run, Invalid, Closed };
    // Handles a line typed by the user; `command` is set for Action::Run.
    Action feed(const std::string& line, std::string& command);

private:
    std::string build() const;

    std::vector<MenuItem> items_;
    std::vector<std::string> answers_;
    int item_ = -1;  // entry whose questions are being asked
    bool active_ = false;
};

}  // namespace console
