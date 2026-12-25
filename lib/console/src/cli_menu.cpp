#include "cli_menu.h"

#include "cli_text.h"

namespace console {

void Menu::open() {
    active_ = true;
    item_ = -1;
    answers_.clear();
}

void Menu::close() {
    active_ = false;
    item_ = -1;
    answers_.clear();
}

void Menu::cancel() {
    if (item_ >= 0) {
        open();
    } else {
        close();
    }
}

std::string Menu::prompt() const {
    if (item_ < 0) {
        return "menu> ";
    }
    return std::string(items_[item_].questions[answers_.size()].text) + ": ";
}

std::string Menu::text() const {
    std::string out;
    for (size_t i = 0; i < items_.size(); ++i) {
        const std::string n = std::to_string(i + 1);
        out += std::string(4 - n.size(), ' ') + n + "  " + items_[i].label + "\n";
    }
    return out + "   q  Leave the menu\n";
}

std::string Menu::build() const {
    const MenuItem& item = items_[item_];
    std::string out;
    for (const char* p = item.command; *p; ++p) {
        const size_t n = p[0] == '%' && p[1] >= '1' && p[1] <= '9' ? static_cast<size_t>(p[1] - '1') : answers_.size();
        if (n < answers_.size()) {
            out += item.questions[n].quoted ? quote(answers_[n]) : answers_[n];
            ++p;
        } else {
            out += *p;
        }
    }
    return out;
}

Menu::Action Menu::feed(const std::string& line, std::string& command) {
    if (item_ < 0) {
        const std::string choice = lower(trim(line));
        if (choice.empty()) {
            return Action::ShowList;
        }
        if (choice == "q" || choice == "quit" || choice == "exit" || choice == "0") {
            close();
            return Action::Closed;
        }
        size_t n = 0;
        for (char c : choice) {
            if (c < '0' || c > '9' || n > items_.size()) {
                return Action::Invalid;
            }
            n = n * 10 + static_cast<size_t>(c - '0');
        }
        if (n < 1 || n > items_.size()) {
            return Action::Invalid;
        }
        item_ = static_cast<int>(n - 1);
    } else {
        const MenuQuestion& q = items_[item_].questions[answers_.size()];
        if (trim(line).empty() && !q.optional) {
            cancel();
            return Action::ShowList;
        }
        answers_.push_back(q.quoted ? line : trim(line));
    }
    if (answers_.size() < items_[item_].questions.size()) {
        return Action::None;
    }
    command = build();
    open();
    return Action::Run;
}

}  // namespace console
