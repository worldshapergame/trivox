#ifndef MINIUPNPCSTRINGS_H_INCLUDED
#define MINIUPNPCSTRINGS_H_INCLUDED
/* made by hand for Trivox (upstream generates it with CMake from miniupnpcstrings.h.cmake) */
#if defined(_WIN32)
#define OS_STRING "Windows"
#elif defined(__ANDROID__)
#define OS_STRING "Android"
#else
#define OS_STRING "Linux"
#endif
#define MINIUPNPC_VERSION_STRING "2.3.5"
#define UPNP_VERSION_MAJOR 1
#define UPNP_VERSION_MINOR 1
#define UPNP_VERSION_STRING "UPnP/1.1"
#endif
