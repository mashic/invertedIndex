#include "benchmark.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static struct timeval start_time;
static const char* current_query = NULL;
static size_t memory_before = 0;
FILE* benchmark_file = NULL;

void benchmark_start(const char* query) {
    current_query = query;
    gettimeofday(&start_time, NULL);
    memory_before = get_memory_usage();
}

benchmark_result_t benchmark_end(int doc_count) {
    struct timeval end_time;
    gettimeofday(&end_time, NULL);
    
    // Calculate elapsed time in milliseconds
    double elapsed_ms = (end_time.tv_sec - start_time.tv_sec) * 1000.0;
    elapsed_ms += (end_time.tv_usec - start_time.tv_usec) / 1000.0;
    
    size_t memory_after = get_memory_usage();
    
    benchmark_result_t result = {
        .query = current_query,
        .doc_count = doc_count,
        .time_ms = elapsed_ms,
        .memory_before = memory_before,
        .memory_after = memory_after
    };
    
    return result;
}

void benchmark_log(FILE* log_file, benchmark_result_t result) {
    if (!log_file) return;
    
    fprintf(log_file, "QUERY: %s\n", result.query);
    fprintf(log_file, "  Matching documents: %d\n", result.doc_count);
    fprintf(log_file, "  Execution time: %.3f ms\n", result.time_ms);
    fprintf(log_file, "  Memory before: %zu KB\n", result.memory_before);
    fprintf(log_file, "  Memory after: %zu KB\n", result.memory_after);
    fprintf(log_file, "  Memory change: %zd KB\n\n", 
            (long)result.memory_after - (long)result.memory_before);
    
    fflush(log_file);
}

size_t get_memory_usage() {
    FILE* file = fopen("/proc/self/status", "r");
    if (!file) return 0;
    
    char line[128];
    size_t memory = 0;
    
    while (fgets(line, sizeof(line), file)) {
        if (strncmp(line, "VmRSS:", 6) == 0) {
            sscanf(line, "VmRSS: %zu", &memory);
            break;
        }
    }
    
    fclose(file);
    return memory;
}