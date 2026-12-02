#include "consolepp/console.hpp"

#include <boost/asio/post.hpp>
#include <boost/asio/windows/object_handle.hpp>
#include <windows.h>

#include <algorithm>
#include <array>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace consolepp {
namespace {

boost::system::system_error console_error(char const *operation)
{
    return {
        {static_cast<int>(GetLastError()), boost::system::system_category()},
        operation
    };
}

class console_mode
{
public:
    console_mode(HANDLE handle, DWORD enable, DWORD disable) : handle_(handle)
    {
        if (!GetConsoleMode(handle_, &previous_)
            || !SetConsoleMode(handle_, (previous_ | enable) & ~disable))
        {
            throw invalid_console{};
        }
    }

    console_mode(console_mode const &) = delete;
    console_mode &operator=(console_mode const &) = delete;

    ~console_mode()
    {
        restore();
    }

    void restore() noexcept
    {
        if (handle_ != nullptr)
        {
            SetConsoleMode(std::exchange(handle_, nullptr), previous_);
        }
    }

private:
    HANDLE handle_;
    DWORD previous_ = 0;
};

boost::asio::windows::object_handle open_input(boost::asio::io_context &context)
{
    boost::asio::windows::object_handle input{context};
    auto const process = GetCurrentProcess();
    HANDLE handle = nullptr;
    if (!DuplicateHandle(
            process,
            GetStdHandle(STD_INPUT_HANDLE),
            process,
            &handle,
            0,
            FALSE,
            DUPLICATE_SAME_ACCESS))
    {
        throw invalid_console{};
    }

    boost::system::error_code error;
    input.assign(handle, error);
    if (error)
    {
        CloseHandle(handle);
        throw boost::system::system_error{error, "assign console input"};
    }
    return input;
}

extent viewport_size(HANDLE output)
{
    CONSOLE_SCREEN_BUFFER_INFO info{};
    if (!GetConsoleScreenBufferInfo(output, &info))
    {
        throw invalid_console{};
    }

    return {
        info.srWindow.Right - info.srWindow.Left + 1,
        info.srWindow.Bottom - info.srWindow.Top + 1};
}

bool high_surrogate(wchar_t value)
{
    return value >= 0xD800 && value <= 0xDBFF;
}

void append_utf8(std::wstring_view text, byte_storage &output)
{
    if (text.empty())
    {
        return;
    }

    auto const length = static_cast<int>(text.size());
    auto const size = WideCharToMultiByte(
        CP_UTF8, 0, text.data(), length, nullptr, 0, nullptr, nullptr);
    if (size == 0)
    {
        throw console_error("encode console input");
    }

    auto const offset = output.size();
    output.resize(offset + static_cast<std::size_t>(size));
    if (WideCharToMultiByte(
            CP_UTF8,
            0,
            text.data(),
            length,
            reinterpret_cast<char *>(output.data() + offset),
            size,
            nullptr,
            nullptr)
        == 0)
    {
        throw console_error("encode console input");
    }
}

// Hold back an incomplete UTF-8 character when a caller splits its writes.
std::size_t complete_prefix(bytes data)
{
    auto const start = data.size() > 3 ? data.size() - 3 : 0;
    for (auto index = data.size(); index > start;)
    {
        --index;
        auto const octet = data[index];
        if ((octet & 0xC0) == 0x80)
        {
            continue;
        }
        auto const width = octet >= 0xF0 && octet <= 0xF4 ? 4u
                         : octet >= 0xE0 && octet <= 0xEF ? 3u
                         : octet >= 0xC2 && octet <= 0xDF ? 2u
                                                          : 1u;
        return data.size() - index < width ? index : data.size();
    }
    return data.size();
}

void write_utf8(HANDLE output, bytes data)
{
    if (data.empty())
    {
        return;
    }
    if (data.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
    {
        throw std::length_error{
            "console write exceeds Windows conversion limit"};
    }

    auto const *source = reinterpret_cast<char const *>(data.data());
    auto const length = static_cast<int>(data.size());
    auto const size =
        MultiByteToWideChar(CP_UTF8, 0, source, length, nullptr, 0);
    if (size == 0)
    {
        throw console_error("decode console output");
    }

    std::wstring text(static_cast<std::size_t>(size), L'\0');
    if (MultiByteToWideChar(CP_UTF8, 0, source, length, text.data(), size) == 0)
    {
        throw console_error("decode console output");
    }

    std::wstring_view remaining{text};
    while (!remaining.empty())
    {
        constexpr std::size_t maximum_chunk = 8192;
        auto count = std::min(remaining.size(), maximum_chunk);
        if (count < remaining.size() && high_surrogate(remaining[count - 1]))
        {
            --count;
        }
        DWORD written = 0;
        if (!WriteConsoleW(
                output,
                remaining.data(),
                static_cast<DWORD>(count),
                &written,
                nullptr))
        {
            throw console_error("write console output");
        }
        if (written == 0)
        {
            throw boost::system::system_error{
                boost::system::errc::make_error_code(
                    boost::system::errc::io_error),
                "write console output"};
        }
        remaining.remove_prefix(written);
    }
}

}  // namespace

struct console::impl : std::enable_shared_from_this<impl>
{
    explicit impl(boost::asio::io_context &context)
      : executor_(context.get_executor()),
        input_{open_input(context)},
        output_{GetStdHandle(STD_OUTPUT_HANDLE)},
        input_mode_{
            input_.native_handle(),
            ENABLE_PROCESSED_INPUT | ENABLE_WINDOW_INPUT
                | ENABLE_VIRTUAL_TERMINAL_INPUT | ENABLE_EXTENDED_FLAGS,
            ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT | ENABLE_QUICK_EDIT_MODE},
        output_mode_{
            output_,
            ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING,
            0},
        size_{viewport_size(output_)}
    {
    }

    void post_initial_size()
    {
        boost::asio::post(executor_, [weak = weak_from_this()] {
            if (auto state = weak.lock();
                state && state->owner_ && state->input_.is_open())
            {
                state->size_ = viewport_size(state->output_);
                state->owner_->on_size_changed();
            }
        });
    }

    void await_input()
    {
        input_.async_wait(
            [weak = weak_from_this()](boost::system::error_code error) {
                if (auto state = weak.lock(); state && state->input_.is_open())
                {
                    if (error || !state->read_input())
                    {
                        state->stop();
                        state->schedule_completion();
                    }
                }
            });
    }

    bool read_input()
    {
        std::array<INPUT_RECORD, 128> records;
        DWORD count = 0;
        // The wait guarantees a record for the sole reader of this input
        // buffer.
        if (!ReadConsoleInputW(
                input_.native_handle(),
                records.data(),
                static_cast<DWORD>(records.size()),
                &count))
        {
            return false;
        }

        auto text = std::exchange(input_tail_, {});
        bool resized = false;
        for (auto const &record : std::span{records.data(), count})
        {
            if (record.EventType == KEY_EVENT)
            {
                auto const &key = record.Event.KeyEvent;
                auto const character = key.uChar.UnicodeChar;
                auto const control = key.dwControlKeyState
                                   & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED);
                auto const null_input = control
                                     && (key.wVirtualKeyCode == '2'
                                         || key.wVirtualKeyCode == VK_SPACE);
                // The console host supplies VT sequences as Unicode key
                // records. Alt-numpad input can also deliver a character on Alt
                // release.
                auto const alt_release =
                    key.wVirtualKeyCode == VK_MENU && character != L'\0';
                if ((key.bKeyDown && (character != L'\0' || null_input))
                    || alt_release)
                {
                    text.append(key.wRepeatCount, character);
                }
            }
            else if (record.EventType == WINDOW_BUFFER_SIZE_EVENT)
            {
                resized = true;
            }
        }

        if (!text.empty() && high_surrogate(text.back()))
        {
            input_tail_.push_back(text.back());
            text.pop_back();
        }
        append_utf8(text, input_bytes_);
        schedule_completion();

        if (resized)
        {
            auto const current = viewport_size(output_);
            if (current.width != size_.width || current.height != size_.height)
            {
                size_ = current;
                owner_->on_size_changed();
            }
        }

        if (input_.is_open())
        {
            await_input();
        }
        return true;
    }

    void start_read(std::function<void(bytes)> continuation)
    {
        if (read_)
        {
            throw std::logic_error{"a console read is already pending"};
        }
        read_ = std::move(continuation);
        schedule_completion();
    }

    void schedule_completion()
    {
        if (!read_ || completion_posted_
            || (input_.is_open() && input_bytes_.empty()))
        {
            return;
        }

        boost::asio::post(executor_, [weak = weak_from_this()] {
            if (auto state = weak.lock(); state && state->owner_)
            {
                state->completion_posted_ = false;
                auto continuation = std::exchange(state->read_, {});
                auto data = std::exchange(state->input_bytes_, {});
                continuation(bytes{data});
            }
        });
        completion_posted_ = true;
    }

    void write(bytes data)
    {
        if (!input_.is_open())
        {
            throw boost::system::system_error{
                boost::asio::error::bad_descriptor};
        }

        byte_storage combined;
        if (!output_tail_.empty())
        {
            combined = output_tail_;
            combined.append(data.data(), data.size());
            data = combined;
        }

        auto const complete = complete_prefix(data);
        write_utf8(output_, data.first(complete));
        auto const tail = data.subspan(complete);
        output_tail_.assign(tail.data(), tail.size());
    }

    boost::system::error_code stop() noexcept
    {
        input_bytes_.clear();
        input_mode_.restore();
        output_mode_.restore();
        boost::system::error_code error;
        if (input_.is_open())
        {
            input_.close(error);
        }
        return error;
    }

    boost::asio::io_context::executor_type executor_;
    boost::asio::windows::object_handle input_;
    HANDLE output_;
    console_mode input_mode_;
    console_mode output_mode_;
    extent size_;
    console *owner_ = nullptr;
    std::function<void(bytes)> read_;
    byte_storage input_bytes_;
    std::wstring input_tail_;
    byte_storage output_tail_;
    bool completion_posted_ = false;
};

console::console(boost::asio::io_context &context)
  : pimpl_(std::make_shared<impl>(context))
{
    pimpl_->owner_ = this;
    pimpl_->post_initial_size();
    pimpl_->await_input();
}

console::~console()
{
    pimpl_->owner_ = nullptr;
    pimpl_->stop();
}

void console::start_read(std::function<void(bytes)> continuation)
{
    pimpl_->start_read(std::move(continuation));
}

void console::write(bytes data)
{
    if (!data.empty())
    {
        pimpl_->write(data);
    }
}

bool console::is_alive() const
{
    return pimpl_->input_.is_open();
}

void console::close()
{
    auto const error = pimpl_->stop();
    pimpl_->schedule_completion();
    if (error)
    {
        throw boost::system::system_error{error, "close console"};
    }
}

extent console::size() const
{
    return viewport_size(pimpl_->output_);
}

}  // namespace consolepp
