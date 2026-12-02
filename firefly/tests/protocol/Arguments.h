/** Own native fixture arguments as UTF-8; upstream LibMain uses narrow CRT argv on Windows. */
#pragma once

#include <AK/ByteBuffer.h>
#include <AK/ByteString.h>
#include <AK/Vector.h>
#include <LibMain/Main.h>

namespace Firefly::Tests {
class ProtocolArguments {
    AK_MAKE_NONCOPYABLE(ProtocolArguments);

    AK_MAKE_NONMOVABLE(ProtocolArguments);

public:
    ProtocolArguments() = default;

    ErrorOr<void> initialize(Main::Arguments);

    Main::Arguments arguments() const
    {
        return m_arguments;
    }

private:
    Main::Arguments m_arguments;
#ifdef AK_OS_WINDOWS
    Vector<ByteString> m_storage;
    Vector<StringView> m_views;
    Vector<char*> m_argv;
#endif
};
}
