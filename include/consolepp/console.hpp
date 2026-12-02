#pragma once

#include "consolepp/core.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/signals2.hpp>

#include <concepts>  // IWYU pragma: keep
#include <functional>
#include <memory>
#include <type_traits>
#include <utility>

namespace consolepp {

//* =========================================================================
/// An exception that is thrown whenever the console cannot perform a
/// function due to a failure in an OS primitive.
//* =========================================================================
struct invalid_console
{
};

//* =========================================================================
/// A structure that encapsulates the size of a console.
//* =========================================================================
struct CONSOLEPP_EXPORT extent final
{
    /// A horizontal width.
    int width;

    /// A vertical height.
    int height;
};

//* =========================================================================
/// A class that represents a console.
///
/// \par Usage
/// Construct a console by passing an io_context object. Asynchronous reads
/// and console size notifications are dispatched through that context.
/// Serialize calls to the console, including destruction, with its handlers.
/// On Windows, standard input and output must be attached to a VT-capable
/// console. Console++ must be the sole reader of its input buffer.
/// Input and output use UTF-8 bytes.
/// \code
/// consolepp::console csl{my_io_context};
/// \endcode
///
/// \par
/// You can write to the console by passing in any sequence of bytes.  A
/// UDL is supplied for easy conversion of string literals.
/// \code
/// using namespace consolepp::literals;
/// std::vector<consolepp::byte> hello = { 74, 101, 108, 108, 111, 44, 32 };
/// csl.write(hello);
/// csl.write("world!\n"_cb);
/// \endcode
///
/// \par
/// Reads are performed asynchronously, and require a function to be passed
/// that is called back when the read completes.
/// \code
/// std::vector<consolepp::byte_storage> input;
/// csl.async_read(
///     [&input](consolepp::bytes data)
///     {
///         input.insert(input.end(), data.begin(), data.end());
///     });
/// \endcode
///
/// \par
/// The console can also be queried about its size.  You can also be notified
/// whenever the console size changes by registering with the on_size_changed
/// signal.
/// \code
/// auto size = csl.size();
/// csl.on_size_changed.connect(
///     [&]()
///     {
///         size = csl.size();
///     });
/// \endcode
///
/// \par Channel
/// The console aligns with the channel concept used across other related
/// libraries, including Server++, Terminal++ and Telnet++.
//* =========================================================================
class CONSOLEPP_EXPORT console final
{
public:
    //* =====================================================================
    /// Constructor
    //* =====================================================================
    explicit console(boost::asio::io_context &io_context);

    //* =====================================================================
    /// Copy Constructor
    //* =====================================================================
    console(console const &) = delete;

    //* =====================================================================
    /// Destructor
    //* =====================================================================
    ~console();

    //* =====================================================================
    /// Copy Assignment
    //* =====================================================================
    console &operator=(console const &) = delete;

    //* =====================================================================
    /// Write data to the console.
    //* =====================================================================
    void write(bytes data);

    //* =====================================================================
    /// \brief Read from the console, with the data being forwarded to the
    /// passed continuation.
    /// Only one read may be pending. A second pending read throws
    /// std::logic_error. EOF, a read error, or close completes a pending read
    /// with an empty span and leaves the console closed.
    /// Destruction discards outstanding completions.
    //* =====================================================================
    template <class ReadContinuation>
        requires(std::invocable<ReadContinuation, bytes>)
    void async_read(ReadContinuation &&read_continuation)
    {
        if constexpr (
            std::is_copy_constructible_v<std::decay_t<ReadContinuation>>)
        {
            start_read(std::forward<ReadContinuation>(read_continuation));
        }
        else
        {
            auto continuation =
                std::make_shared<std::decay_t<ReadContinuation>>(
                    std::forward<ReadContinuation>(read_continuation));
            start_read([continuation = std::move(continuation)](bytes data) {
                std::invoke(*continuation, data);
            });
        }
    }

    //* =====================================================================
    /// \brief Returns whether the console is alive or not.
    //* =====================================================================
    [[nodiscard]] bool is_alive() const;

    //* =====================================================================
    /// \brief Closes the console.
    //* =====================================================================
    void close();

    //* =====================================================================
    /// Returns the size of the console.
    //* =====================================================================
    [[nodiscard]] extent size() const;

    //* =====================================================================
    /// A callback for when the console size changes.
    //* =====================================================================
    boost::signals2::signal<void()> on_size_changed;  // NOLINT

private:
    void start_read(std::function<void(bytes)> continuation);

    struct impl;
    std::shared_ptr<impl> pimpl_;
};

}  // namespace consolepp
