#ifndef _CACHE_STAT_H_
#define _CACHE_STAT_H_

#define CACHE_POLICY_LRU      0  // Classical Least Recently Used
#define CACHE_POLICY_LFU      1  // Classical Least Frequently Used
#define CACHE_POLICY_LECAR    2  // Vanilla LeCaR (HotStorage '18 Paper)
#define CACHE_POLICY_LECAR_A  3  // Novel LeCaR-A (Adaptive Dynamic Frequency Aging)

struct cache_stat {
  int policy;          // Active policy (0=LRU, 1=LFU, 2=LECAR, 3=LECAR_A)
  uint total_refs;     // Total cache lookups (bget calls)
  uint hits;           // Cache hits
  uint misses;         // Cache misses
  uint hit_ratio_pct;  // Hit ratio scaled by 10 (e.g. 745 = 74.5%)
  uint w_lru;          // Current weight for LRU expert (0 to 1000)
  uint w_lfu;          // Current weight for LFU expert (0 to 1000)
  uint lru_evicts;     // Number of evictions decided by LRU
  uint lfu_evicts;     // Number of evictions decided by LFU
  uint hist_lru_hits;  // Misses found in H_LRU (regret penalizing LRU)
  uint hist_lfu_hits;  // Misses found in H_LFU (regret penalizing LFU)
  uint aging_count;    // Total frequency aging passes performed
};

#endif
