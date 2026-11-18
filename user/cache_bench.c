#include "kernel/types.h"
#include "kernel/stat.h"
#include "kernel/fcntl.h"
#include "kernel/cache_stat.h"
#include "user/user.h"

#define BSIZE        1024
#define SCAN_BLOCKS  36   // Exceeds NBUF (30 buffers) to trigger cache pollution

static char buf[BSIZE];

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
create_dummy_file(const char *name, int blocks)
{
  int fd = open(name, O_CREATE | O_WRONLY);
  if (fd < 0) {
    printf("Failed to create file: %s\n", name);
    exit(1);
  }
  for (int i = 0; i < BSIZE; i++) {
    buf[i] = (char)('A' + (i % 26));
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

// Workload 1: Temporal Locality (tight loop on small working set)
static void
run_temporal_workload(int iterations)
{
  char filename[16];
  for (int it = 0; it < iterations; it++) {
    int f_idx = it % 3;
    filename[0] = 't'; filename[1] = 'e'; filename[2] = 'm'; filename[3] = 'p';
    filename[4] = '_'; filename[5] = '0' + f_idx; filename[6] = '\0';

    int fd = open(filename, O_RDONLY);
    if (fd >= 0) {
      while (read(fd, buf, BSIZE) > 0) {}
      close(fd);
    }
  }
}

// Workload 2: Sequential Streaming Scan (causes cache pollution in LRU)
static void
run_scan_workload(int iterations)
{
  for (int it = 0; it < iterations; it++) {
    int fd = open("large_scan", O_RDONLY);
    if (fd >= 0) {
      while (read(fd, buf, BSIZE) > 0) {}
      close(fd);
    }
  }
}

// Workload 3: Phase-Shift & Stale Frequency Trap
// Working set size = 18 legacy blocks + 24 active blocks = 42 blocks (> NBUF=30).
// Pure LFU traps 18 dead blocks, leaving only 12 buffers for 24 active blocks!
static void
run_phase_shift_workload(void)
{
  char filename[16];

  // Step 1: Accumulate heavy frequency on Legacy files (18 blocks total)
  for (int it = 0; it < 50; it++) {
    int f_idx = it % 2;
    filename[0] = 'l'; filename[1] = 'e'; filename[2] = 'g'; filename[3] = 'a';
    filename[4] = 'c'; filename[5] = 'y'; filename[6] = '_';
    filename[7] = '0' + f_idx; filename[8] = '\0';

    int fd = open(filename, O_RDONLY);
    if (fd >= 0) {
      while (read(fd, buf, BSIZE) > 0) {}
      close(fd);
    }
  }

  // Step 2: Working Set Shift! Legacy files are completely DEAD.
  // Now loop heavily on New Active files (24 blocks total)
  for (int it = 0; it < 45; it++) {
    int f_idx = it % 3;
    filename[0] = 'a'; filename[1] = 'c'; filename[2] = 't'; filename[3] = 'i';
    filename[4] = 'v'; filename[5] = 'e'; filename[6] = '_';
    filename[7] = '0' + f_idx; filename[8] = '\0';

    int fd = open(filename, O_RDONLY);
    if (fd >= 0) {
      while (read(fd, buf, BSIZE) > 0) {}
      close(fd);
    }

    // Occasional scan to challenge LRU
    if ((it % 8) == 0) {
      int sfd = open("large_scan", O_RDONLY);
      if (sfd >= 0) {
        while (read(sfd, buf, BSIZE) > 0) {}
        close(sfd);
      }
    }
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
  printf("  LeCaR & LeCaR-A 4-Way Cache Replacement Benchmark\n");
  printf("  CSL301 OS Final Project (USENIX HotStorage '18 + Novelty)\n");
  printf("============================================================\n\n");

  printf("[*] Generating test datasets on disk (Working Set > NBUF 30 buffers)...\n");
  char fname[16];
  // 3 temporal files of 3 blocks each = 9 blocks
  for (int i = 0; i < 3; i++) {
    fname[0] = 't'; fname[1] = 'e'; fname[2] = 'm'; fname[3] = 'p';
    fname[4] = '_'; fname[5] = '0' + i; fname[6] = '\0';
    create_dummy_file(fname, 3);
  }
  // 2 legacy files of 9 blocks each = 18 blocks
  for (int i = 0; i < 2; i++) {
    fname[0] = 'l'; fname[1] = 'e'; fname[2] = 'g'; fname[3] = 'a';
    fname[4] = 'c'; fname[5] = 'y'; fname[6] = '_';
    fname[7] = '0' + i; fname[8] = '\0';
    create_dummy_file(fname, 9);
  }
  // 3 active files of 8 blocks each = 24 blocks (Total Legacy+Active = 42 blocks > 30)
  for (int i = 0; i < 3; i++) {
    fname[0] = 'a'; fname[1] = 'c'; fname[2] = 't'; fname[3] = 'i';
    fname[4] = 'v'; fname[5] = 'e'; fname[6] = '_';
    fname[7] = '0' + i; fname[8] = '\0';
    create_dummy_file(fname, 8);
  }
  create_dummy_file("large_scan", SCAN_BLOCKS);
  printf("[+] Datasets ready: Legacy (18 blks), Active (24 blks), Scan (36 blks).\n\n");

  struct cache_stat phase_temporal[4];
  struct cache_stat phase_scan[4];
  struct cache_stat phase_shift[4];
  struct cache_stat overall[4];

  printf("[*] Executing 4-Way Evaluation: LRU vs LFU vs Vanilla LeCaR vs LeCaR-A...\n\n");

  for (int p = 0; p < 4; p++) {
    printf("--> Benchmarking: %s ...\n", get_policy_name(p));

    // Phase 1: Pure Temporal Locality
    cache_policy(p);
    run_temporal_workload(40);
    cache_stats(&phase_temporal[p]);

    // Phase 2: Sequential Streaming Scan (Cache Pollution Test)
    cache_policy(p);
    run_scan_workload(10);
    cache_stats(&phase_scan[p]);

    // Phase 3: Phase-Shift & Stale Frequency Trap
    cache_policy(p);
    run_phase_shift_workload();
    cache_stats(&phase_shift[p]);

    // Combined Realistic Workload
    cache_policy(p);
    run_temporal_workload(25);
    run_scan_workload(6);
    run_phase_shift_workload();
    cache_stats(&overall[p]);
  }

  printf("\n========================================================================\n");
  printf("  PHASE 1: TEMPORAL LOCALITY WORKLOAD (Looping Small Working Set)\n");
  printf("========================================================================\n");
  print_pad_str("Policy", 20); printf(" | ");
  print_pad_str("Lookups", 8); printf(" | ");
  print_pad_str("Hits", 6); printf(" | ");
  print_pad_str("Misses", 6); printf(" | ");
  print_pad_str("Hit Ratio", 10); printf("\n");
  printf("------------------------------------------------------------------------\n");
  for (int p = 0; p < 4; p++) {
    print_pad_str(get_policy_name(p), 20); printf(" | ");
    print_pad_int(phase_temporal[p].total_refs, 8); printf(" | ");
    print_pad_int(phase_temporal[p].hits, 6); printf(" | ");
    print_pad_int(phase_temporal[p].misses, 6); printf(" | ");
    printf("%d.%d%%\n", phase_temporal[p].hit_ratio_pct / 10, phase_temporal[p].hit_ratio_pct % 10);
  }

  printf("\n========================================================================\n");
  printf("  PHASE 2: STREAMING SCAN WORKLOAD (Cache Pollution Test)\n");
  printf("========================================================================\n");
  print_pad_str("Policy", 20); printf(" | ");
  print_pad_str("Lookups", 8); printf(" | ");
  print_pad_str("Hits", 6); printf(" | ");
  print_pad_str("Misses", 6); printf(" | ");
  print_pad_str("Hit Ratio", 10); printf("\n");
  printf("------------------------------------------------------------------------\n");
  for (int p = 0; p < 4; p++) {
    print_pad_str(get_policy_name(p), 20); printf(" | ");
    print_pad_int(phase_scan[p].total_refs, 8); printf(" | ");
    print_pad_int(phase_scan[p].hits, 6); printf(" | ");
    print_pad_int(phase_scan[p].misses, 6); printf(" | ");
    printf("%d.%d%%\n", phase_scan[p].hit_ratio_pct / 10, phase_scan[p].hit_ratio_pct % 10);
  }

  printf("\n========================================================================\n");
  printf("  PHASE 3: PHASE-SHIFT & STALE FREQUENCY TRAP (Working Set Changes)\n");
  printf("========================================================================\n");
  print_pad_str("Policy", 20); printf(" | ");
  print_pad_str("Lookups", 8); printf(" | ");
  print_pad_str("Hits", 6); printf(" | ");
  print_pad_str("Misses", 6); printf(" | ");
  print_pad_str("Hit Ratio", 10); printf("\n");
  printf("------------------------------------------------------------------------\n");
  for (int p = 0; p < 4; p++) {
    print_pad_str(get_policy_name(p), 20); printf(" | ");
    print_pad_int(phase_shift[p].total_refs, 8); printf(" | ");
    print_pad_int(phase_shift[p].hits, 6); printf(" | ");
    print_pad_int(phase_shift[p].misses, 6); printf(" | ");
    printf("%d.%d%%\n", phase_shift[p].hit_ratio_pct / 10, phase_shift[p].hit_ratio_pct % 10);
  }

  printf("\n========================================================================\n");
  printf("  OVERALL COMBINED PERFORMANCE SUMMARY ACROSS POLICIES                  \n");
  printf("========================================================================\n");
  print_pad_str("Policy", 20); printf(" | ");
  print_pad_str("Lookups", 8); printf(" | ");
  print_pad_str("Hits", 6); printf(" | ");
  print_pad_str("Misses", 6); printf(" | ");
  print_pad_str("Hit Ratio", 10); printf("\n");
  printf("------------------------------------------------------------------------\n");
  for (int p = 0; p < 4; p++) {
    print_pad_str(get_policy_name(p), 20); printf(" | ");
    print_pad_int(overall[p].total_refs, 8); printf(" | ");
    print_pad_int(overall[p].hits, 6); printf(" | ");
    print_pad_int(overall[p].misses, 6); printf(" | ");
    printf("%d.%d%%\n", overall[p].hit_ratio_pct / 10, overall[p].hit_ratio_pct % 10);
  }
  printf("------------------------------------------------------------------------\n\n");

  printf("=== Novelty Verification: LeCaR-A vs Vanilla LeCaR Telemetry ===\n");
  printf("  Vanilla LeCaR:   W_LRU=%d/1000, W_LFU=%d/1000, Aging Passes=%d\n",
         overall[2].w_lru, overall[2].w_lfu, overall[2].aging_count);
  printf("  LeCaR-A (Novel): W_LRU=%d/1000, W_LFU=%d/1000, Aging Passes=%d\n",
         overall[3].w_lru, overall[3].w_lfu, overall[3].aging_count);
  printf("  LeCaR-A Regret:  H_LRU hits=%d (penalized LRU), H_LFU hits=%d (penalized LFU)\n",
         overall[3].hist_lru_hits, overall[3].hist_lfu_hits);
  printf("========================================================================\n\n");

  exit(0);
}
