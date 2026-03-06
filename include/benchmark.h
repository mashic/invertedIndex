#ifndef BENCHMARK_H
#define BENCHMARK_H

#include <stdio.h>
#include <time.h>
#include <sys/time.h>
#include <sys/resource.h>

typedef struct benchmark_result {
    const char* query;
    int doc_count;
    double time_ms;
    size_t memory_before;
    size_t memory_after;
} benchmark_result_t;

// Start timing a query
void benchmark_start(const char* query);

// End timing and return results
benchmark_result_t benchmark_end(int doc_count);

// Log benchmark results to file
void benchmark_log(FILE* log_file, benchmark_result_t result);

// Get current memory usage in KB
size_t get_memory_usage();

#endif // BENCHMARK_H