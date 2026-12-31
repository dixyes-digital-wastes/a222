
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

#define TraceInfo(...) \
    TraceLoggingWrite( \
        A222TraceProvider, \
        "Info", \
        TraceLoggingLevel(TRACE_LEVEL_INFORMATION), \
        TraceLoggingFunctionName(), \
        __VA_ARGS__)

#define TraceError(...) \
    TraceLoggingWrite( \
        A222TraceProvider, \
        "Error", \
        TraceLoggingLevel(TRACE_LEVEL_ERROR), \
        TraceLoggingFunctionName(), \
        __VA_ARGS__)

#define TraceIRQL() \
    TraceLoggingWrite( \
        A222TraceProvider, \
        "IRQL", \
        TraceLoggingLevel(TRACE_LEVEL_VERBOSE), \
        TraceLoggingFunctionName(), \
        TraceLoggingInt32(KeGetCurrentIrql(), "CurrentIRQL"))

#if DBG
#define A222LogError(...) \
    DbgPrintEx(DPFLTR_IHVNETWORK_ID, DPFLTR_ERROR_LEVEL, "[a222] ERR: " __VA_ARGS__)
#define A222LogInfo(...) \
    DbgPrintEx(DPFLTR_IHVNETWORK_ID, DPFLTR_INFO_LEVEL, "[a222] " __VA_ARGS__)
#define A222LogDebug(...) \
    DbgPrintEx(DPFLTR_IHVNETWORK_ID, DPFLTR_TRACE_LEVEL, "[a222] DBG: " __VA_ARGS__)
#else
#define A222LogError(...) ((void)0)
#define A222LogInfo(...)  ((void)0)
#define A222LogDebug(...) ((void)0)
#endif
