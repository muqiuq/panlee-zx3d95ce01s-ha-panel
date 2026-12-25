#pragma once

// Single-line editor for a VT100 terminal: cursor keys, history, completion, UTF-8. Lines longer than the
// terminal scroll horizontally. Input arrives byte by byte (feed), drawing happens in refresh(), so a
// pasted line costs one redraw per batch and not one per character.
#include <functional>
#include <string>
#include <vector>

namespace console {

class LineEditor {
public:
    using Write = std::function<void(const std::string&)>;
    // Returns replacements for the word that ends at the cursor; `head` is the line up to the cursor,
    // `wordStart` is preset to the start of its last space-separated word.
    using Complete = std::function<std::vector<std::string>(const std::string& head, size_t& wordStart)>;

    enum class Event {
        None,
        Line,      // Enter: fetch it with takeLine()
        TooLong,   // Enter, but the line exceeded the limit and was dropped
        Cancel,    // Ctrl-C
    };

    LineEditor(Write write, Complete complete, size_t maxLine = 1024, size_t columns = 80);

    void setPrompt(const std::string& prompt);  // may contain color codes
    void setAssist(bool on);                    // history and completion (off for menu answers)

    // After an event other than None the line is closed: print the output, then call show().
    Event feed(char c);
    std::string takeLine();

    // Draws what changed since the last call.
    void refresh();
    // Removes prompt and input from the screen / draws them again, for output in between.
    void hide();
    void show();
    bool visible() const { return visible_; }

    const std::vector<std::string>& history() const { return history_; }

private:
    enum class Esc { None, Start, Csi, Ss3 };

    void insert(char c);
    void eraseRange(size_t from, size_t to);
    size_t prev(size_t pos) const;
    size_t next(size_t pos) const;
    size_t wordLeft(size_t pos) const;
    size_t wordRight(size_t pos) const;
    void moveTo(size_t pos);
    void setLine(const std::string& s);
    void historyStep(int step);
    void complete();
    void escape(char final);
    Event close(Event e);
    void draw();

    Write write_;
    Complete complete_;
    size_t maxLine_;
    size_t columns_;
    std::string prompt_;
    size_t promptWidth_ = 0;
    bool assist_ = true;

    std::string line_;
    std::string closed_;
    size_t cursor_ = 0;  // byte offset, always at a character boundary
    bool tooLong_ = false;
    bool lastWasCr_ = false;

    Esc esc_ = Esc::None;
    std::string escParams_;

    bool visible_ = false;
    bool redraw_ = false;   // everything, otherwise only bytes appended after drawn_
    size_t drawn_ = 0;      // bytes of line_ on the screen (valid while !redraw_)
    size_t left_ = 0;       // first visible character

    std::vector<std::string> history_;
    size_t historyPos_ = 0;
    std::string draft_;
};

}  // namespace console
