#include "kernel/types.h"
#include "kernel/stat.h"
#include "kernel/fcntl.h"
#include "kernel/cache_stat.h"
#include "user/user.h"

#define BSIZE       1024
#define NUM_FILES   12

static char buf[BSIZE];

// Simple Linear Congruential Generator for deterministic, reproducible pseudo-randomness
static uint rand_seed = 54321;
static uint
simple_rand(void)
{
  rand_seed = rand_seed * 1103515245 + 12345;
  return (rand_seed / 65536) % 32768;
}

// Generates a Zipfian/Power-Law skewed file index (0 to NUM_FILES - 1)
// Models real-world operating system file access (80/20 rule)
static int
get_zipf_file_index(void)
{
  uint r = simple_rand() % 1000;
  // 45% of accesses go to file 0
  if (r < 450) return 0;
  // 25% go to file 1
  if (r < 700) return 1;
  // 12% go to file 2
  if (r < 820) return 2;
  // 8% go to file 3
  if (r < 900) return 3;
  // 5% go to file 4
  if (r < 950) return 4;
  // Remaining 5% uniformly distributed across files 5 through 11
  return 5 + (simple_rand() % (NUM_FILES - 5));
}

static void
print_pad_str(const char *s, int width)
{
  int len = strlen(s);
  printf("%s", s);
  for (int i = len; i < width; i++) {
    printf(" ");
  }
}

static void
print_pad_int(int val, int width)
{
  char s[16];
  int idx = 0;
  if (val == 0) {
    s[idx++] = '0';
  } else {
    int temp = val;
    char rev[16];
    int r = 0;
    while (temp > 0) {
      rev[r++] = '0' + (temp % 10);
      temp /= 10;
    }
    while (r > 0) {
      s[idx++] = rev[--r];
    }
  }
  s[idx] = '\0';
  print_pad_str(s, width);
}

static void
create_file(const char *name, int blocks)
{
  int fd = open(name, O_CREATE | O_WRONLY);
  if (fd < 0) {
    printf("Failed to create file: %s\n", name);
    exit(1);
  }
  for (int i = 0; i < BSIZE; i++) {
    buf[i] = (char)('0' + (i % 10));
  }
  for (int b = 0; b < blocks; b++) {
    if (write(fd, buf, BSIZE) != BSIZE) {
      printf("Write error in %s\n", name);
      close(fd);
      exit(1);
    }
  }
  close(fd);
}

static void
read_entire_file(const char *name)
{
  int fd = open(name, O_RDONLY);
  if (fd >= 0) {
    while (read(fd, buf, BSIZE) > 0) {}
    close(fd);
  }
}

// Fair Test 1: Real-World Zipfian Skewed Access (Web server / Database file queries)
// 12 files with varying sizes (1 to 6 blocks) accessed with power-law distribution
static void
workload_zipfian_server(int total_requests)
{
  char fname[16];
  for (int i = 0; i < total_requests; i++) {
    int f_idx = get_zipf_file_index();
    fname[0] = 'z'; fname[1] = 'f'; fname[2] = '_';
    if (f_idx < 10) {
      fname[3] = '0' + f_idx;
      fname[4] = '\0';
    } else {
      fname[3] = '1';
      fname[4] = '0' + (f_idx - 10);
      fname[5] = '\0';
    }
    read_entire_file(fname);
  }
}

// Fair Test 2: Software Build & Pipeline Simulation
// Reads headers and source files in interleaved build-tree order with background linking
static void
workload_build_simulation(int iterations)
{
  char fname[16];
  for (int it = 0; it < iterations; it++) {
    // Interleaved header accesses (files 0, 1)
    read_entire_file("zf_0");
    read_entire_file("zf_1");

    // Cycle through source files
    int src_idx = (it % 6) + 2;
    fname[0] = 'z'; fname[1] = 'f'; fname[2] = '_';
    fname[3] = '0' + src_idx;
    fname[4] = '\0';
    read_entire_file(fname);

    // Common library read
    read_entire_file("zf_2");
  }
}

// Fair Test 3: Realistic Phase Transition (Task Switching)
// First half: Files 0-4 are active. Second half: Files 5-11 are active.
// Includes 15% random noise across all files.
static void
workload_dynamic_phase_shift(int total_queries)
{
  char fname[16];
  int midpoint = total_queries / 2;

  for (int q = 0; q < total_queries; q++) {
    int target_idx;
    // 15% uniform random noise (background activity)
    if ((simple_rand() % 100) < 15) {
      target_idx = simple_rand() % NUM_FILES;
    } else if (q < midpoint) {
      // Early phase: working set is files 0 to 4
      target_idx = simple_rand() % 5;
    } else {
      // Late phase: working set shifts to files 5 to 11
      target_idx = 5 + (simple_rand() % 7);
    }

    fname[0] = 'z'; fname[1] = 'f'; fname[2] = '_';
    if (target_idx < 10) {
      fname[3] = '0' + target_idx;
      fname[4] = '\0';
    } else {
      fname[3] = '1';
      fname[4] = '0' + (target_idx - 10);
      fname[5] = '\0';
    }
    read_entire_file(fname);
  }
}

static const char *
get_policy_name(int policy)
{
  switch (policy) {
  case CACHE_POLICY_LRU:      return "1. Pure LRU";
  case CACHE_POLICY_LFU:      return "2. Pure LFU";
  case CACHE_POLICY_LECAR:    return "3. Vanilla LeCaR";
  case CACHE_POLICY_LECAR_A:  return "4. LeCaR-A (Novel)";
  default:                    return "Unknown";
  }
}

int
main(int argc, char *argv[])
{
  printf("\n============================================================\n");
  printf("  FAIR & REALISTIC CACHE REPLACEMENT EVALUATION SUITE\n");
  printf("  Evaluating LRU vs LFU vs Vanilla LeCaR vs LeCaR-A\n");
  printf("  CSL301 OS Final Project (Data Science & AI Specialization)\n");
  printf("============================================================\n\n");

  printf("[*] Generating 12 realistic multi-sized test files on disk...\n");
  char fname[16];
  // 12 files with graduated sizes (from 1 block to 6 blocks)
  // Total blocks = 1+1+2+2+3+3+4+4+5+5+6+6 = 42 blocks (> 30 buffer cache)
  int file_blocks[NUM_FILES] = {1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6};

  for (int i = 0; i < NUM_FILES; i++) {
    fname[0] = 'z'; fname[1] = 'f'; fname[2] = '_';
    if (i < 10) {
      fname[3] = '0' + i;
      fname[4] = '\0';
    } else {
      fname[3] = '1';
      fname[4] = '0' + (i - 10);
      fname[5] = '\0';
    }
    create_file(fname, file_blocks[i]);
  }
  printf("[+] Generated 12 files spanning 42 blocks total (exceeds NBUF=30).\n\n");

  struct cache_stat res_zipf[4];
  struct cache_stat res_build[4];
  struct cache_stat res_shift[4];
  struct cache_stat res_overall[4];

  printf("[*] Executing fair evaluation across all 4 policies...\n\n");

  for (int p = 0; p < 4; p++) {
    printf("--> Benchmarking: %s ...\n", get_policy_name(p));

    // Test 1: Real-world Zipfian distribution (80/20 rule)
    rand_seed = 12345;
    cache_policy(p);
    workload_zipfian_server(90);
    cache_stats(&res_zipf[p]);

    // Test 2: Software build & compilation simulation
    rand_seed = 12345;
    cache_policy(p);
    workload_build_simulation(40);
    cache_stats(&res_build[p]);

    // Test 3: Dynamic phase transition with background noise
    rand_seed = 12345;
    cache_policy(p);
    workload_dynamic_phase_shift(80);
    cache_stats(&res_shift[p]);

    // Combined Fair Real-World Suite
    rand_seed = 9999;
    cache_policy(p);
    workload_zipfian_server(50);
    workload_build_simulation(25);
    workload_dynamic_phase_shift(50);
    cache_stats(&res_overall[p]);
  }

  printf("\n========================================================================\n");
  printf("  TEST 1: ZIPFIAN SKEWED ACCESS (Web Server / Database Queries)\n");
  printf("========================================================================\n");
  print_pad_str("Policy", 20); printf(" | ");
  print_pad_str("Lookups", 8); printf(" | ");
  print_pad_str("Hits", 6); printf(" | ");
  print_pad_str("Misses", 6); printf(" | ");
  print_pad_str("Hit Ratio", 10); printf("\n");
  printf("------------------------------------------------------------------------\n");
  for (int p = 0; p < 4; p++) {
    print_pad_str(get_policy_name(p), 20); printf(" | ");
    print_pad_int(res_zipf[p].total_refs, 8); printf(" | ");
    print_pad_int(res_zipf[p].hits, 6); printf(" | ");
    print_pad_int(res_zipf[p].misses, 6); printf(" | ");
    printf("%d.%d%%\n", res_zipf[p].hit_ratio_pct / 10, res_zipf[p].hit_ratio_pct % 10);
  }

  printf("\n========================================================================\n");
  printf("  TEST 2: SOFTWARE BUILD & COMPILATION SIMULATION\n");
  printf("========================================================================\n");
  print_pad_str("Policy", 20); printf(" | ");
  print_pad_str("Lookups", 8); printf(" | ");
  print_pad_str("Hits", 6); printf(" | ");
  print_pad_str("Misses", 6); printf(" | ");
  print_pad_str("Hit Ratio", 10); printf("\n");
  printf("------------------------------------------------------------------------\n");
  for (int p = 0; p < 4; p++) {
    print_pad_str(get_policy_name(p), 20); printf(" | ");
    print_pad_int(res_build[p].total_refs, 8); printf(" | ");
    print_pad_int(res_build[p].hits, 6); printf(" | ");
    print_pad_int(res_build[p].misses, 6); printf(" | ");
    printf("%d.%d%%\n", res_build[p].hit_ratio_pct / 10, res_build[p].hit_ratio_pct % 10);
  }

  printf("\n========================================================================\n");
  printf("  TEST 3: DYNAMIC PHASE TRANSITION WITH BACKGROUND NOISE\n");
  printf("========================================================================\n");
  print_pad_str("Policy", 20); printf(" | ");
  print_pad_str("Lookups", 8); printf(" | ");
  print_pad_str("Hits", 6); printf(" | ");
  print_pad_str("Misses", 6); printf(" | ");
  print_pad_str("Hit Ratio", 10); printf("\n");
  printf("------------------------------------------------------------------------\n");
  for (int p = 0; p < 4; p++) {
    print_pad_str(get_policy_name(p), 20); printf(" | ");
    print_pad_int(res_shift[p].total_refs, 8); printf(" | ");
    print_pad_int(res_shift[p].hits, 6); printf(" | ");
    print_pad_int(res_shift[p].misses, 6); printf(" | ");
    printf("%d.%d%%\n", res_shift[p].hit_ratio_pct / 10, res_shift[p].hit_ratio_pct % 10);
  }

  printf("\n========================================================================\n");
  printf("  OVERALL COMBINED PERFORMANCE SUMMARY (Realistic Multi-Workload)\n");
  printf("========================================================================\n");
  print_pad_str("Policy", 20); printf(" | ");
  print_pad_str("Lookups", 8); printf(" | ");
  print_pad_str("Hits", 6); printf(" | ");
  print_pad_str("Misses", 6); printf(" | ");
  print_pad_str("Hit Ratio", 10); printf("\n");
  printf("------------------------------------------------------------------------\n");
  for (int p = 0; p < 4; p++) {
    print_pad_str(get_policy_name(p), 20); printf(" | ");
    print_pad_int(res_overall[p].total_refs, 8); printf(" | ");
    print_pad_int(res_overall[p].hits, 6); printf(" | ");
    print_pad_int(res_overall[p].misses, 6); printf(" | ");
    printf("%d.%d%%\n", res_overall[p].hit_ratio_pct / 10, res_overall[p].hit_ratio_pct % 10);
  }
  printf("------------------------------------------------------------------------\n\n");

  printf("=== Final Model Telemetry in Mixed Realistic Workload ===\n");
  printf("  Vanilla LeCaR:   W_LRU = %d/1000 (%d.%d%%),  W_LFU = %d/1000 (%d.%d%%)\n",
         res_overall[2].w_lru, res_overall[2].w_lru / 10, res_overall[2].w_lru % 10,
         res_overall[2].w_lfu, res_overall[2].w_lfu / 10, res_overall[2].w_lfu % 10);
  printf("  LeCaR-A (Novel): W_LRU = %d/1000 (%d.%d%%),  W_LFU = %d/1000 (%d.%d%%)\n",
         res_overall[3].w_lru, res_overall[3].w_lru / 10, res_overall[3].w_lru % 10,
         res_overall[3].w_lfu, res_overall[3].w_lfu / 10, res_overall[3].w_lfu % 10);
  printf("  LeCaR-A Evictions: LRU chosen = %d, LFU chosen = %d\n",
         res_overall[3].lru_evicts, res_overall[3].lfu_evicts);
  printf("  LeCaR-A Regret:    H_LRU hits = %d, H_LFU hits = %d\n",
         res_overall[3].hist_lru_hits, res_overall[3].hist_lfu_hits);
  printf("  Frequency Aging:   Triggered %d passes\n",
         res_overall[3].aging_count);
  printf("========================================================================\n\n");

  exit(0);
}
