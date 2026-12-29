#pragma once

#if defined(_WIN32) && !defined(XV_STATIC)
#ifdef XVPIXEL_BUILD
#define XVPIXEL_API __declspec(dllexport)
#else
#define XVPIXEL_API __declspec(dllimport)
#endif
#elif defined(__GNUC__)
#define XVPIXEL_API __attribute__((visibility("default")))
#else
#define XVPIXEL_API
#endif
