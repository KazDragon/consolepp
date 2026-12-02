#include "consolepp/console.hpp"

#include <boost/asio/buffer.hpp>
#include <boost/asio/error.hpp>
#include <boost/asio/posix/stream_descriptor.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/signal_set.hpp>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#include <array>
#include <stdexcept>

namespace consolepp {

namespace {

constexpr int default_read_buffer_size = 1024;

// ==========================================================================
// SET_CONSOLE_MODE
// ==========================================================================
termios set_console_mode(int descriptor)
{
    termios old_attributes;

    if (::tcgetattr(descriptor, &old_attributes) == 0)
    {
        if (auto const new_attributes =
                [&] {
                    auto new_attrs = old_attributes;
                    new_attrs.c_lflag &=
                        static_cast<tcflag_t>(~(ICANON | ECHO));
                    return new_attrs;
                }();
            ::tcsetattr(descriptor, TCSANOW, &new_attributes) != 0)
        {
            throw invalid_console();
        }
    }
    else
    {
        throw invalid_console();
    }

    return old_attributes;
}

// ==========================================================================
// RESTORE_CONSOLE_MODE
// ==========================================================================
void restore_console_mode(int descriptor, termios const &attributes)
{
    ::tcsetattr(descriptor, TCSANOW, &attributes);
}

class console_mode
{
public:
    explicit console_mode(int descriptor)
      : descriptor_(descriptor), previous_(set_console_mode(descriptor))
    {
    }

    console_mode(console_mode const &) = delete;
    console_mode &operator=(console_mode const &) = delete;

    ~console_mode()
    {
        restore();
    }

    void restore() noexcept
    {
        if (descriptor_ != -1)
        {
            restore_console_mode(std::exchange(descriptor_, -1), previous_);
        }
    }

private:
    int descriptor_;
    termios previous_;
};

boost::asio::posix::stream_descriptor duplicate_stdin(
    boost::asio::io_context &context)
{
    boost::asio::posix::stream_descriptor stream{context};
    auto const descriptor = ::fcntl(STDIN_FILENO, F_DUPFD_CLOEXEC, 0);
    if (descriptor == -1)
    {
        throw invalid_console();
    }

    boost::system::error_code error;
    stream.assign(descriptor, error);
    if (error)
    {
        ::close(descriptor);
        throw boost::system::system_error{error, "assign console descriptor"};
    }

    return stream;
}

// ==========================================================================
// GET_CONSOLE_SIZE
// ==========================================================================
extent get_console_size(int descriptor)
{
    auto const window_size = [descriptor] {
        if (winsize ws; ioctl(descriptor, TIOCGWINSZ, &ws) < 0)
        {
            throw invalid_console();
        }
        else
        {
            return ws;
        }
    }();

    return {window_size.ws_col, window_size.ws_row};
}

// ==========================================================================
// WRITE_ALL
// ==========================================================================
void write_all(boost::asio::posix::stream_descriptor &stream, bytes const &data)
{
    auto const *position = data.data();
    auto remaining = data.size();

    while (remaining != 0)
    {
        auto error = boost::system::error_code{};
        auto const bytes_written = stream.write_some(
            boost::asio::const_buffer{position, remaining}, error);

        if (error == boost::asio::error::interrupted)
        {
            continue;
        }

        if (error)
        {
            throw boost::system::system_error{error, "write_some"};
        }

        position += bytes_written;
        remaining -= bytes_written;
    }
}

}  // namespace

// ==========================================================================
// CONSOLE::IMPLEMENTATION STRUCTURE
// ==========================================================================
struct console::impl : std::enable_shared_from_this<impl>
{
    explicit impl(boost::asio::io_context &context)
      : stream_{duplicate_stdin(context)},
        signals_{context, SIGWINCH},
        mode_{stream_.native_handle()}
    {
    }

    void await_resize()
    {
        signals_.async_wait([weak = weak_from_this()](
                                boost::system::error_code const &error, int) {
            if (auto state = weak.lock();
                !error && state && state->owner_ && state->stream_.is_open())
            {
                state->owner_->on_size_changed();
                if (state->stream_.is_open())
                {
                    state->await_resize();
                }
            }
        });
    }

    void start_read(std::function<void(bytes)> continuation)
    {
        if (read_pending_)
        {
            throw std::logic_error{"a console read is already pending"};
        }

        auto buffer =
            std::make_shared<std::array<byte, default_read_buffer_size>>();
        auto complete = [state = shared_from_this(),
                         buffer,
                         continuation = std::move(continuation)](
                            boost::system::error_code const &error,
                            std::size_t count) {
            state->read_pending_ = false;
            if (!state->owner_)
            {
                return;
            }

            if (error || count == 0 || !state->stream_.is_open())
            {
                state->stop();
                continuation({});
                return;
            }

            continuation(bytes{buffer->data(), count});
        };

        if (stream_.is_open())
        {
            stream_.async_read_some(
                boost::asio::buffer(*buffer), std::move(complete));
        }
        else
        {
            boost::asio::post(
                stream_.get_executor(), [complete = std::move(complete)] {
                    complete(boost::asio::error::operation_aborted, 0);
                });
        }
        read_pending_ = true;
    }

    boost::system::error_code stop() noexcept
    {
        boost::system::error_code ignored;
        boost::system::error_code error;
        signals_.cancel(ignored);
        signals_.clear(ignored);
        mode_.restore();
        if (stream_.is_open())
        {
            stream_.close(error);
        }
        return error;
    }

    boost::asio::posix::stream_descriptor stream_;
    boost::asio::signal_set signals_;
    console_mode mode_;
    console *owner_ = nullptr;
    bool read_pending_ = false;
};

console::console(boost::asio::io_context &io_context)
  : pimpl_(std::make_shared<impl>(io_context))
{
    pimpl_->owner_ = this;
    pimpl_->await_resize();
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
        write_all(pimpl_->stream_, data);
    }
}

bool console::is_alive() const
{
    return pimpl_->stream_.is_open();
}

void console::close()
{
    if (auto const error = pimpl_->stop())
    {
        throw boost::system::system_error{error, "close console"};
    }
}

extent console::size() const
{
    return get_console_size(STDIN_FILENO);
}

}  // namespace consolepp
