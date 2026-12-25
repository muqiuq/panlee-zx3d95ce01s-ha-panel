#include "line_editor.h"

#include <stdlib.h>

#include <algorithm>

#include "cli_text.h"

namespace console {

namespace {

constexpr size_t kHistory = 20;
constexpr size_t kMaxHistoryLine = 512;

bool isContinuation(char c) {
    return (static_cast<unsigned char>(c) & 0xC0) == 0x80;
}

size_t countChars(const std::string& s, size_t from, size_t to) {
    size_t n = 0;
    for (size_t i = from; i < to; ++i) {
        n += !isContinuation(s[i]);
    }
    return n;
}

size_t visibleWidth(const std::string& s) {
    size_t n = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\x1b') {
            while (i < s.size() && s[i] != 'm') {
                ++i;
            }
        } else {
            n += !isContinuation(s[i]);
        }
    }
    return n;
}

}  // namespace

LineEditor::LineEditor(Write write, Complete complete, size_t maxLine, size_t columns)
    : write_(std::move(write)), complete_(std::move(complete)), maxLine_(maxLine), columns_(columns) {}

void LineEditor::setPrompt(const std::string& prompt) {
    prompt_ = prompt;
    promptWidth_ = visibleWidth(prompt);
    redraw_ = true;
}

void LineEditor::setAssist(bool on) {
    assist_ = on;
}

std::string LineEditor::takeLine() {
    std::string s;
    s.swap(closed_);
    return s;
}

size_t LineEditor::prev(size_t pos) const {
    while (pos > 0 && isContinuation(line_[--pos])) {
    }
    return pos;
}

size_t LineEditor::next(size_t pos) const {
    if (pos < line_.size()) {
        ++pos;
    }
    while (pos < line_.size() && isContinuation(line_[pos])) {
        ++pos;
    }
    return pos;
}

size_t LineEditor::wordLeft(size_t pos) const {
    while (pos > 0 && line_[pos - 1] == ' ') {
        --pos;
    }
    while (pos > 0 && line_[pos - 1] != ' ') {
        --pos;
    }
    return pos;
}

size_t LineEditor::wordRight(size_t pos) const {
    while (pos < line_.size() && line_[pos] == ' ') {
        ++pos;
    }
    while (pos < line_.size() && line_[pos] != ' ') {
        ++pos;
    }
    return pos;
}

void LineEditor::moveTo(size_t pos) {
    if (pos != cursor_) {
        cursor_ = pos;
        redraw_ = true;
    }
}

void LineEditor::insert(char c) {
    if (tooLong_) {
        return;
    }
    if (line_.size() >= maxLine_) {
        tooLong_ = true;
        return;
    }
    if (cursor_ == line_.size()) {
        line_ += c;
    } else {
        line_.insert(cursor_, 1, c);
        redraw_ = true;
    }
    ++cursor_;
}

void LineEditor::eraseRange(size_t from, size_t to) {
    if (to > from) {
        line_.erase(from, to - from);
        cursor_ = from;
        redraw_ = true;
    }
}

void LineEditor::setLine(const std::string& s) {
    line_ = s;
    cursor_ = line_.size();
    redraw_ = true;
}

void LineEditor::historyStep(int step) {
    if (!assist_ || (step < 0 ? historyPos_ == 0 : historyPos_ >= history_.size())) {
        return;
    }
    if (historyPos_ == history_.size()) {
        draft_ = line_;
    }
    historyPos_ += step;
    setLine(historyPos_ == history_.size() ? draft_ : history_[historyPos_]);
}

void LineEditor::complete() {
    if (!assist_ || !complete_ || tooLong_) {
        return;
    }
    const std::string head = line_.substr(0, cursor_);
    size_t start = head.rfind(' ') == std::string::npos ? 0 : head.rfind(' ') + 1;
    const std::vector<std::string> words = complete_(head, start);
    if (words.empty() || start > head.size()) {
        write_("\a");
        return;
    }
    std::string word = commonPrefix(words);
    const bool unique = words.size() == 1;
    if (unique && !word.empty() && word.back() != '.' && word.back() != '[' &&
        (cursor_ == line_.size() || line_[cursor_] != ' ')) {
        word += ' ';
    }
    if ((unique || word.size() > head.size() - start) && line_.size() + word.size() <= maxLine_) {
        line_.replace(start, cursor_ - start, word);
        cursor_ = start + word.size();
        redraw_ = true;
        return;
    }
    // Ambiguous: list the choices below the line.
    refresh();
    std::string out = "\r\n";
    size_t col = 0;
    for (const std::string& w : words) {
        if (col > 0 && col + w.size() + 2 > columns_) {
            out += "\r\n";
            col = 0;
        }
        out += w + "  ";
        col += w.size() + 2;
    }
    write_(out + "\r\n");
    redraw_ = true;
}

void LineEditor::escape(char final) {
    const bool word = escParams_.find(";5") != std::string::npos || escParams_.find(";3") != std::string::npos;
    switch (final) {
        case 'A': historyStep(-1); break;
        case 'B': historyStep(1); break;
        case 'C': moveTo(word ? wordRight(cursor_) : next(cursor_)); break;
        case 'D': moveTo(word ? wordLeft(cursor_) : prev(cursor_)); break;
        case 'H': moveTo(0); break;
        case 'F': moveTo(line_.size()); break;
        case '~':
            switch (atoi(escParams_.c_str())) {
                case 1:
                case 7: moveTo(0); break;
                case 4:
                case 8: moveTo(line_.size()); break;
                case 3: eraseRange(cursor_, next(cursor_)); break;
                default: break;
            }
            break;
        default: break;
    }
}

LineEditor::Event LineEditor::close(Event e) {
    refresh();
    write_(e == Event::Cancel ? "^C\r\n" : "\r\n");
    visible_ = false;
    if (e == Event::Line && tooLong_) {
        e = Event::TooLong;
    }
    if (e == Event::Line) {
        if (assist_ && !trim(line_).empty() && line_.size() <= kMaxHistoryLine &&
            (history_.empty() || history_.back() != line_)) {
            if (history_.size() >= kHistory) {
                history_.erase(history_.begin());
            }
            history_.push_back(line_);
        }
        closed_.swap(line_);
    }
    std::string().swap(line_);  // releases the memory of a long import line, too
    draft_.clear();
    cursor_ = 0;
    left_ = 0;
    tooLong_ = false;
    historyPos_ = history_.size();
    redraw_ = true;
    return e;
}

LineEditor::Event LineEditor::feed(char c) {
    const bool afterCr = lastWasCr_;
    lastWasCr_ = c == '\r';

    if (esc_ == Esc::Start) {
        esc_ = Esc::None;
        if (c == '[' || c == 'O') {
            esc_ = c == '[' ? Esc::Csi : Esc::Ss3;
            escParams_.clear();
            return Event::None;
        }
        if (c == 'b') {
            moveTo(wordLeft(cursor_));
            return Event::None;
        }
        if (c == 'f') {
            moveTo(wordRight(cursor_));
            return Event::None;
        }
        // Escape alone: the character counts as usual.
    } else if (esc_ != Esc::None) {
        if (c >= 0x40 && c <= 0x7E) {
            esc_ = Esc::None;
            escape(c);
            return Event::None;
        }
        if (c >= 0x20 && c < 0x40 && escParams_.size() < 16) {
            escParams_ += c;
            return Event::None;
        }
        esc_ = Esc::None;  // not a key sequence
    }

    switch (c) {
        case '\r': return close(Event::Line);
        case '\n': return afterCr ? Event::None : close(Event::Line);
        case '\t': complete(); break;
        case '\x1b': esc_ = Esc::Start; break;
        case '\b':
        case '\x7f': eraseRange(prev(cursor_), cursor_); break;
        case 0x01: moveTo(0); break;                                   // Ctrl-A
        case 0x02: moveTo(prev(cursor_)); break;                       // Ctrl-B
        case 0x03: return close(Event::Cancel);                        // Ctrl-C
        case 0x04: eraseRange(cursor_, next(cursor_)); break;          // Ctrl-D
        case 0x05: moveTo(line_.size()); break;                        // Ctrl-E
        case 0x06: moveTo(next(cursor_)); break;                       // Ctrl-F
        case 0x0B: eraseRange(cursor_, line_.size()); break;           // Ctrl-K
        case 0x0C: write_("\x1b[2J\x1b[H"); redraw_ = true; break;     // Ctrl-L
        case 0x0E: historyStep(1); break;                              // Ctrl-N
        case 0x10: historyStep(-1); break;                             // Ctrl-P
        case 0x15: eraseRange(0, cursor_); break;                      // Ctrl-U
        case 0x17: eraseRange(wordLeft(cursor_), cursor_); break;      // Ctrl-W
        default:
            if (static_cast<unsigned char>(c) >= 0x20) {
                insert(c);
            }
            break;
    }
    return Event::None;
}

void LineEditor::draw() {
    const size_t room = columns_ > promptWidth_ + 2 ? columns_ - promptWidth_ - 1 : 1;
    const size_t total = countChars(line_, 0, line_.size());
    const size_t col = countChars(line_, 0, cursor_);
    left_ = std::min(left_, total > room ? total - room : 0);  // keep the window filled after deleting
    if (col < left_) {
        left_ = col;
    } else if (col > left_ + room) {
        left_ = col - room;
    }
    size_t from = 0;
    for (size_t i = 0; i < left_; ++i) {
        from = next(from);
    }
    size_t to = from;
    for (size_t i = 0; i < room && to < line_.size(); ++i) {
        to = next(to);
    }
    std::string out = "\r" + prompt_ + line_.substr(from, to - from) + "\x1b[K";
    if (cursor_ != to) {
        out += '\r';
        const size_t column = promptWidth_ + col - left_;
        if (column > 0) {
            out += "\x1b[" + std::to_string(column) + "C";
        }
    }
    write_(out);
}

void LineEditor::refresh() {
    if (!visible_ || (!redraw_ && drawn_ == line_.size())) {
        return;
    }
    // Typing at the end of a line that fits: just echo.
    if (!redraw_ && left_ == 0 && drawn_ < line_.size() && line_.size() + promptWidth_ < columns_) {
        write_(line_.substr(drawn_));
    } else {
        draw();
    }
    redraw_ = false;
    drawn_ = line_.size();
}

void LineEditor::hide() {
    if (visible_) {
        write_("\r\x1b[K");
        visible_ = false;
    }
}

void LineEditor::show() {
    visible_ = true;
    redraw_ = true;
    refresh();
}

}  // namespace console
