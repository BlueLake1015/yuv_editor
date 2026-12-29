#pragma once

#if defined(_WIN32) && !defined(XV_STATIC)
#ifdef XVMEDIA_BUILD
#define XVMEDIA_API __declspec(dllexport)
#else
#define XVMEDIA_API __declspec(dllimport)
#endif
#elif defined(__GNUC__)
#define XVMEDIA_API __attribute__((visibility("default")))
#else
#define XVMEDIA_API
#endif
