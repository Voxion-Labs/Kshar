/* Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved. */
/* Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE. */

#ifndef KSHAR_EXPORT_H
#define KSHAR_EXPORT_H

#ifdef KSHAR_STATIC_DEFINE
#define KSHAR_API
#define KSHAR_LOCAL
#elif defined(_WIN32) || defined(__CYGWIN__)
#ifdef KSHAR_EXPORTS
#define KSHAR_API __declspec(dllexport)
#else
#define KSHAR_API __declspec(dllimport)
#endif
#define KSHAR_LOCAL
#elif (defined(__GNUC__) && (__GNUC__ >= 4)) || defined(__clang__)
#define KSHAR_API __attribute__((visibility("default")))
#define KSHAR_LOCAL __attribute__((visibility("hidden")))
#else
#define KSHAR_API
#define KSHAR_LOCAL
#endif

#ifdef __cplusplus
#define KSHAR_C_EXTERN_BEGIN extern "C" {
#define KSHAR_C_EXTERN_END }
#else
#define KSHAR_C_EXTERN_BEGIN
#define KSHAR_C_EXTERN_END
#endif

#if defined(_MSC_VER)
#define KSHAR_NOINLINE __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
#define KSHAR_NOINLINE __attribute__((noinline))
#else
#define KSHAR_NOINLINE
#endif

#define KSHAR_CACHELINE_SIZE 64U

#endif /* KSHAR_EXPORT_H */
