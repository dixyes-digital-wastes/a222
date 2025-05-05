
#pragma once

#include <TraceLoggingProvider.h>
#include <evntrace.h>

TRACELOGGING_DECLARE_PROVIDER(A222TraceProvider);

#define TraceLoggingNetAdapter(adapter) \
    TraceLoggingPointer((adapter), "NetAdapter")

#define TraceLoggingFunctionName() TraceLoggingWideString(__FUNCTIONW__, "Function")

#define TraceEntry(...) \
    TraceLoggingWrite( \
        A222TraceProvider, \
        "FunctionEntry", \
        TraceLoggingLevel(TRACE_LEVEL_VERBOSE), \
        TraceLoggingFunctionName(), \
        __VA_ARGS__)

#define TraceExitResult(result) \
    TraceLoggingWrite( \
        A222TraceProvider, \
        "FunctionExitResult", \
        TraceLoggingLevel(TRACE_LEVEL_VERBOSE), \
        TraceLoggingFunctionName(), \
        TraceLoggingNTStatus((result), "Status"))

#define TraceDebug(...) \
    TraceLoggingWrite( \
        A222TraceProvider, \
        "Debug", \
        TraceLoggingLevel(TRACE_LEVEL_VERBOSE), \
        TraceLoggingFunctionName(), \
        __VA_ARGS__)

#define TraceError(...) \
    TraceLoggingWrite( \
        A222TraceProvider, \
        "Error", \
        TraceLoggingLevel(TRACE_LEVEL_ERROR), \
        TraceLoggingFunctionName(), \
        __VA_ARGS__)
