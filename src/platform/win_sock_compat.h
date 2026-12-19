// ============================================================================
//  platform/win_sock_compat.h
//
//  Winsock-spelling compatibility shim so the tether sources build on POSIX.
//
//  net/game_server.h carries its own inline abstraction (socket_t /
//  close_socket / init_sockets) behind #ifdef _WIN32.  The tether headers
//  instead use the raw Winsock spelling (SOCKET, INVALID_SOCKET, SOCKET_ERROR,
//  ::closesocket, ::WSAGetLastError, WSAStartup/WSADATA/MAKEWORD, WSAEINTR,
//  WSAEWOULDBLOCK) across ~32 call sites in two files.  Supplying those names
//  on POSIX is far less invasive than rewriting every call site, and keeps the
//  Windows build byte-identical to before.
//
//  LAYER: platform
// ============================================================================
#pragma once

#ifdef _WIN32

#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <winsock2.h>
#  include <ws2tcpip.h>

#else

#  include <sys/socket.h>
#  include <sys/types.h>
#  include <sys/time.h>
#  include <sys/select.h>
#  include <netinet/in.h>
#  include <arpa/inet.h>
#  include <unistd.h>
#  include <cerrno>

using SOCKET = int;

constexpr SOCKET INVALID_SOCKET = -1;
constexpr int    SOCKET_ERROR   = -1;

// WSAStartup/WSACleanup are no-ops outside Winsock; the tether calls them
// unconditionally at socket setup.
struct WSADATA { int unused_; };

inline int WSAStartup(unsigned short /*version*/, WSADATA* /*out*/) { return 0; }
inline int WSACleanup() { return 0; }

inline constexpr unsigned short MAKEWORD(unsigned char lo, unsigned char hi) {
    return static_cast<unsigned short>(lo | (static_cast<unsigned short>(hi) << 8));
}

inline int closesocket(SOCKET s) { return ::close(s); }

// Winsock reports per-call error codes out-of-band; POSIX uses errno.
inline int WSAGetLastError() { return errno; }

#  ifndef WSAEINTR
#    define WSAEINTR EINTR
#  endif
#  ifndef WSAEWOULDBLOCK
#    define WSAEWOULDBLOCK EWOULDBLOCK
#  endif

#endif  // _WIN32
