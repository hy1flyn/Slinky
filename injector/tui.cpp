#include "tui.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <thread>

#ifdef _WIN32
#include <io.h>       // _isatty (StdoutIsTty)
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace Tui {
namespace {

bool g_colour = false;

// ---- mascot art ----
// Taken from the reference launcher's own string table: four walk poses (the tail
// cycles up / mid / down / mid against a four-beat step) plus a separate dead-eye
// pose. The failure pose is deliberately kept out of the cycle so a successful run
// never blinks a dead eye.
constexpr int kDogRows = 8;         // blank + 4 body + 1 leg + 1 ground + blank
constexpr int kDogWidth = 36;
constexpr int kGroundLen = 64;      // scroll buffer, longer than the visible strip
constexpr int kGroundVisible = 25;  // measured from the reference: 25 cells
// Mascot walk cadence, ms per pose (the reference measures 200 ms; 220 felt right).
static const int kFrameMs = 220;

const char *const kBlankRow = "                                    ";
const char *const kGroundStatic = "------------------------------------";

// Verbatim from the reference loader's string blob: six 30-character rows per walking
// pose. Row 0 is the tail cap -- ONE underscore, indented one column further right than the
// tail below it (pose 0: tail at column 0, cap at column 1; pose 1: tail 1, cap 2; pose 2:
// tail 2, cap 3). The failed pose has five rows and no cap; its table starts with a blank
// row so every entry here has exactly kDogRows items.
const char *const kDogFrames[5][kDogRows] = {
    {
     " _                            ",
     "((                  ____      ",
     " \\\\________________( ( e\\____o",
     " (                     _____/ ",
     "  \\___________________/       ",
     "  /   \\           \\  /        ",
     kGroundStatic,
     kBlankRow},
    {
     "  _                           ",
     " ((                 ____      ",
     " ||________________( ( e\\____o",
     " (                     _____/ ",
     "  \\___________________/       ",
     "   )  |           |   )       ",
     kGroundStatic,
     kBlankRow},
    {
     "   _                          ",
     "  //                ____      ",
     " //________________( ( e\\____o",
     " (                     _____/ ",
     "  \\___________________/       ",
     "   \\  /           /   \\       ",
     kGroundStatic,
     kBlankRow},
    {
     "  _                           ",
     " ((                 ____      ",
     " ||________________( ( e\\____o",
     " (                     _____/ ",
     "  \\___________________/       ",
     "  |   )           )   |       ",
     kGroundStatic,
     kBlankRow},
    {kBlankRow,
     "                    ____      ",
     "  _________________( ( x\\____o",
     "//                     _____/ ",
     "||____________________/       ",
     "  |   |           |  |        ",
     kGroundStatic,
     kBlankRow},
};

void sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

}  // namespace

// ---- palette, byte for byte from the reference ----
const char *reset() { return g_colour ? "\x1b[0m" : ""; }
const char *dim() { return g_colour ? "\x1b[38;5;247m" : ""; }
const char *muted() { return g_colour ? "\x1b[38;5;247m" : ""; }
const char *text() { return g_colour ? "\x1b[38;5;246m" : ""; }
const char *white() { return g_colour ? "\x1b[0m" : ""; }
const char *orange() { return g_colour ? "\x1b[38;5;208m" : ""; }
const char *green() { return g_colour ? "\x1b[1;38;5;208m" : ""; }
const char *red() { return g_colour ? "\x1b[38;5;168m" : ""; }
// The reference loader's ERROR heading is written with the high-intensity red SGR
// "\x1b[91m", not a 256-colour index. "\x1b[38;5;210m" is the pale salmon pink that made
// this heading look washed out next to it, so the sequence is now the reference's own.
const char *errorRed() { return g_colour ? "\x1b[91m" : ""; }
const char *yellow() { return g_colour ? "\x1b[38;5;208m" : ""; }

bool EnableAnsi() {
#ifdef _WIN32
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (!out || out == INVALID_HANDLE_VALUE || !GetConsoleMode(out, &mode)) return false;
    g_colour = SetConsoleMode(out, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING) != FALSE;
    return g_colour;
#else
    g_colour = true;
    return true;
#endif
}

bool StdoutIsTty() {
#ifdef _WIN32
    return _isatty(_fileno(stdout)) != 0;
#else
    return isatty(STDOUT_FILENO) != 0;
#endif
}

Screen::Screen(bool animate) : animate_(animate && StdoutIsTty()) {
    // The reference's floor is one irregular line, dashes and underscores mixed at
    // random and different every run.
    std::random_device device;
    std::mt19937 rng(device());
    // The reference's floor mixes roughly 3:2 underscores over dashes; a coin flip read as
    // mostly dashes. Two draws out of five are dashes.
    ground_tile_.reserve(kGroundLen);
    for (int i = 0; i < kGroundLen; i++) ground_tile_.push_back((rng() % 5) < 2 ? '-' : '_');
}

Screen::~Screen() { LeaveScreen(); }

void Screen::Write(const std::string &text) {
    if (composing_) {
        page_buffer_ += text;
        return;
    }
    std::fwrite(text.data(), 1, text.size(), stdout);
    std::fflush(stdout);
}

void Screen::FlushPage() {
    if (page_buffer_.empty()) return;
    composing_ = false;
    std::fwrite(page_buffer_.data(), 1, page_buffer_.size(), stdout);
    std::fflush(stdout);
    page_buffer_.clear();
}

std::string Screen::GroundRow() const {
    std::string row;
    row.reserve(kGroundVisible);
    const int len = (int)ground_tile_.size();
    const int index = len ? ground_offset_ % len : 0;
    for (int i = 0; i < kGroundVisible; i++) row.push_back(len ? ground_tile_[(index + i) % len] : '-');
    return row;
}

std::string Screen::MascotFrame() const {
    if (!animate_) return {};
    const char *const *rows = kDogFrames[failed_ ? 4 : (frame_ % 4)];
    std::string art;
    art.reserve((kDogWidth + 16) * kDogRows);
    for (int r = 0; r < kDogRows; r++) {
        art += "\x1b[2K";           // wipe the row so no old art shows through
        art += white();
        // The ground row scrolls in every pose including the failed one: the error page is
        // exactly where a straight static line stands out most. The failed pose's own
        // ground entry in the frame table is ignored.
        if (r == kDogRows - 2) art += GroundRow();
        else art += rows[r];
        art += "\r\n";
    }
    art += reset();
    return art;
}

void Screen::EnterScreen() {
    if (!animate_ || on_alternate_screen_) return;
    // The reference carries the ESC[?1049h / ESC[?1049l pair, so a run leaves the
    // user's scrollback intact.
    Write("\x1b[?1049h\x1b[?25l");
    on_alternate_screen_ = true;
}

void Screen::LeaveScreen() {
    if (!animate_ || !on_alternate_screen_) return;
    FlushPage();
    std::fwrite("\x1b[?1049l", 1, 8, stdout);
    std::fflush(stdout);
    on_alternate_screen_ = false;
}

void Screen::NewPage() {
    if (!animate_) return;
    EnterScreen();
    // Clear, home, hide the cursor and draw the mascot as one buffered page: writing
    // them separately let the console show a cleared screen and then a half-drawn one.
    composing_ = true;
    page_buffer_.clear();
    Write("\x1b[2J\x1b[H\x1b[?25l");
    Write(MascotFrame());
    last_page_.clear();
}

void Screen::Section(const char *title, const char *title_color) {
    if (!animate_) {
        std::fputs("> ", stdout);
        std::fputs(title, stdout);
        std::fputs("\n\n", stdout);
        std::fflush(stdout);
        return;
    }
    std::string line = orange();
    line += "> ";
    line += title_color ? title_color : orange();
    line += title;
    line += reset();
    line += "\r\n\r\n";
    Write(line);
}

void Screen::Detail(const std::string &label, const std::string &value, const char *colour) {
    if (!animate_) {
        std::fputs(label.c_str(), stdout);
        std::fputs(" - ", stdout);
        std::fputs(value.c_str(), stdout);
        std::fputs("\n\n", stdout);
        std::fflush(stdout);
        return;
    }
    std::string line = muted();
    line += label;
    line += dim();
    line += " - ";
    line += reset();
    line += colour ? colour : white();
    line += value;
    line += reset();
    line += "\r\n\r\n";
    Write(line);
}

void Screen::PlainDetail(const char *label, const char *value, const char *colour) {
    PlainDetailTight(label, value, colour, false);
}

// `tight` = flush against the next row instead of surrounded by a blank line. The
// reference draws the two DOWNLOADING UPDATES rows as one block, so the blank line that
// PlainDetail appends after every row would push "Loader" onto its own paragraph.
void Screen::PlainDetailTight(const char *label, const char *value, const char *colour, bool tight) {
    if (!animate_) {
        std::fputs(label, stdout);
        std::fputs(" - ", stdout);
        std::fputs(value, stdout);
        std::fputs(tight ? "\n" : "\n\n", stdout);
        std::fflush(stdout);
        return;
    }
    std::string line = colour ? colour : white();
    line += label;
    line += " - ";
    line += value;
    line += reset();
    line += tight ? "\r\n" : "\r\n\r\n";
    Write(line);
    // Remember where this row sits so RewriteLastDetail can come back to it. A non-tight
    // row is followed by a blank line, so its own line is two rows up.
    last_detail_rows_ = tight ? 1 : 2;
}

// Replace the row PlainDetailTight just wrote. The cursor is on the line below it (and
// below the blank line, when the row was not tight), so it walks back, erases, and writes
// the new value in the same place. Nothing is appended: the block keeps its size while a
// download changes state.
void Screen::RewriteLastDetail(const char *label, const char *value, const char *colour, bool tight) {
    if (!animate_) {
        std::fputs(label, stdout);
        std::fputs(" - ", stdout);
        std::fputs(value, stdout);
        std::fputs(tight ? "\n" : "\n\n", stdout);
        std::fflush(stdout);
        return;
    }
    if (last_detail_rows_ <= 0) return;
    std::string line = "\x1b[";
    line += std::to_string(last_detail_rows_);
    line += "A\x1b[2K\r";      // up N rows, erase the whole line, carriage return
    line += colour ? colour : white();
    line += label;
    line += " - ";
    line += value;
    line += reset();
    line += tight ? "\r\n" : "\r\n\r\n";
    Write(line);
    last_detail_rows_ = tight ? 1 : 2;
}

void Screen::Emit(const char *colour, const std::string &value) {
    if (!animate_) {
        std::fputs(value.c_str(), stdout);
        std::fputs("\n\n", stdout);
        std::fflush(stdout);
        return;
    }
    // A leading indent is stripped so every message line starts flush left, and a blank
    // line follows so consecutive messages never run together (reference: emit()).
    std::string body = value;
    if (body.compare(0, 2, "  ") == 0) body.erase(0, 2);
    Write(std::string(colour ? colour : white()) + body + reset() + "\r\n\r\n");
}

void Screen::SupportNote() {
    std::string note = white();
    note += "If you need further support, please visit: ";
    note += "https://slinky.gg/contact/";
    note += "\r\n\r\n";
    note += reset();
    Write(note);
}

void Screen::RepaintMascot() {
    if (!animate_) return;
    if (composing_) FlushPage();

    // Advance by elapsed time, not by call count: stages that meet end-to-start repaint
    // back to back, and counting calls made the pose jump twice in a row at every seam.
    if (walking_ && !failed_) {
        auto now = std::chrono::steady_clock::now();
        if (!has_tick_) {
            has_tick_ = true;
            tick_at_ = now + std::chrono::milliseconds(kFrameMs);
        } else if (now >= tick_at_) {
            long long steps = std::chrono::duration_cast<std::chrono::milliseconds>(now - tick_at_).count()
                              / kFrameMs + 1;
            frame_ = (int)((frame_ + steps) % 4);
            ground_offset_ += (int)steps;
            tick_at_ += std::chrono::milliseconds(steps * kFrameMs);
        }
    }

    std::string out = "\x1b[s\x1b[H" + MascotFrame() + "\x1b[u";
    std::fwrite(out.data(), 1, out.size(), stdout);
    std::fflush(stdout);
}

void Screen::SetFailed(bool failed) {
    failed_ = failed;
    if (failed) walking_ = false;
}

void Screen::SetWalking(bool walking) { walking_ = walking; }

void Screen::HoldStage(double seconds) {
    if (!animate_) return;
    // A floor, not a cap: a stage that genuinely takes longer runs to completion.
    auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds((long long)(seconds * 1000));
    while (std::chrono::steady_clock::now() < until) {
        RepaintMascot();
        sleep_ms(150);      // the reference's walk cadence
    }
}

void Screen::FlashStage(int millis) {
    if (!animate_) return;
    auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(millis);
    while (std::chrono::steady_clock::now() < until) {
        RepaintMascot();
        sleep_ms(150);
    }
}

void Screen::CountdownClose(int seconds, const std::string &message, bool line_already_printed) {
    for (int left = seconds; left > 0; --left) {
        std::string line = std::string(green()) + message;
        line += white();
        line += " Loader will close in ";
        line += orange();
        line += std::to_string(left);
        line += orange();
        line += "s.";
        line += reset();
        if (!animate_) {
            std::fputs(message.c_str(), stdout);
            std::fprintf(stdout, " Loader will close in %ds.\n", left);
            std::fflush(stdout);
        } else {
            if (line_already_printed) {
                // Emit left the cursor two rows below the line: step up onto it, erase
                // it and redraw, so the countdown rewrites in place instead of printing
                // a second copy underneath.
                Write("\x1b[s\x1b[2A\x1b[2K" + line + "\x1b[u");
            } else {
                Write(line + "\r\n\r\n");
                line_already_printed = true;
            }
            FlushPage();
        }
        RepaintMascot();
        sleep_ms(1000);
    }
}

// The reference loader prints no dismissal prompt: an error page is shown for a moment and
// the loader exits on its own. This used to write "Press any key to close." and then block
// on _kbhit() until someone pressed something, which left the process (and its image file)
// alive indefinitely when nobody did. The page is now held for a fixed beat so it can be
// read, then the run ends.
bool Screen::WaitForDismissal() {
    if (!animate_) return true;
    FlushPage();
    if (!StdoutIsTty()) return true;   // no console: nothing to hold
#if defined(_WIN32)
    // Hold the error page until the console window is closed. No prompt, no key wait.
    for (;;) {
        Sleep(200);
        HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
        if (!out || out == INVALID_HANDLE_VALUE) return true;
        DWORD mode = 0;
        if (!GetConsoleMode(out, &mode)) return true;   // window closed
    }
#else
    for (;;) {
        sleep_ms(200);
        if (!StdoutIsTty()) return true;
    }
#endif
}

}  // namespace Tui
