// Buffer cache with LeCaR and LeCaR-A Reinforcement Learning Engine.
//
// Incorporates:
// 1. Classical LRU Expert (Recency)
// 2. Classical LFU Expert (Frequency)
// 3. Vanilla LeCaR (HotStorage '18 Paper - Online Regret Minimization)
// 4. LeCaR-A (Our Novel Contribution: Adaptive Half-Life Frequency Decay)
// 5. Configurable Runtime Policy Switching & Comprehensive Diagnostics

#include "types.h"
#include "param.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "riscv.h"
#include "defs.h"
#include "fs.h"
#include "buf.h"
#include "proc.h"
#include "cache_stat.h"

#define LECAR_HIST_SIZE 32
#define AGING_INTERVAL  48

struct hist_entry {
  uint dev;
  uint blockno;
};

struct {
  struct spinlock lock;
  struct buf buf[NBUF];

  // Linked list of all buffers, through prev/next.
  struct buf head;

  // Learning Engine State
  uint logical_time;
  int policy;              // CACHE_POLICY_LRU, CACHE_POLICY_LFU, CACHE_POLICY_LECAR, CACHE_POLICY_LECAR_A
  uint w_lru;              // Fixed-point weight: 0 to 1000 (starts at 500)
  uint w_lfu;              // Fixed-point weight: 0 to 1000 (starts at 500)

  // Shadow History Caches (tracks blocks recently evicted by each policy)
  struct hist_entry h_lru[LECAR_HIST_SIZE];
  int h_lru_ptr;
  int h_lru_len;

  struct hist_entry h_lfu[LECAR_HIST_SIZE];
  int h_lfu_ptr;
  int h_lfu_len;

  // Performance Telemetry Counters
  uint total_refs;
  uint hits;
  uint misses;
  uint lru_evicts;
  uint lfu_evicts;
  uint hist_lru_hits;
  uint hist_lfu_hits;
  uint aging_count;

  uint lcg_seed;
} bcache;

// Pseudo-random integer generator (Linear Congruential Generator)
static uint
rand1000(void)
{
  bcache.lcg_seed = bcache.lcg_seed * 1103515245 + 12345;
  return (bcache.lcg_seed / 65536) % 1000;
}

// Check if a block was evicted by a policy expert and record regret
static int
check_and_remove_history(int is_lru, uint dev, uint blockno)
{
  int i;
  if (is_lru) {
    for (i = 0; i < bcache.h_lru_len; i++) {
      if (bcache.h_lru[i].dev == dev && bcache.h_lru[i].blockno == blockno) {
        bcache.h_lru[i].dev = 0;
        bcache.h_lru[i].blockno = 0;
        return 1;
      }
    }
  } else {
    for (i = 0; i < bcache.h_lfu_len; i++) {
      if (bcache.h_lfu[i].dev == dev && bcache.h_lfu[i].blockno == blockno) {
        bcache.h_lfu[i].dev = 0;
        bcache.h_lfu[i].blockno = 0;
        return 1;
      }
    }
  }
  return 0;
}

// Add evicted block to the corresponding expert's shadow history
static void
add_to_history(int is_lru, uint dev, uint blockno)
{
  if (dev == 0 && blockno == 0)
    return;

  if (is_lru) {
    bcache.h_lru[bcache.h_lru_ptr].dev = dev;
    bcache.h_lru[bcache.h_lru_ptr].blockno = blockno;
    bcache.h_lru_ptr = (bcache.h_lru_ptr + 1) % LECAR_HIST_SIZE;
    if (bcache.h_lru_len < LECAR_HIST_SIZE)
      bcache.h_lru_len++;
  } else {
    bcache.h_lfu[bcache.h_lfu_ptr].dev = dev;
    bcache.h_lfu[bcache.h_lfu_ptr].blockno = blockno;
    bcache.h_lfu_ptr = (bcache.h_lfu_ptr + 1) % LECAR_HIST_SIZE;
    if (bcache.h_lfu_len < LECAR_HIST_SIZE)
      bcache.h_lfu_len++;
  }
}

// Novel Extension: Selective Stale Block Decay (LeCaR-A)
// Decays inactive blocks whose last access is older than the current epoch threshold
static void
lecar_frequency_aging(void)
{
  struct buf *b;
  for (b = bcache.buf; b < bcache.buf + NBUF; b++) {
    // If the buffer hasn't been accessed in the last 40 ticks, decay its frequency aggressively
    if (bcache.logical_time - b->access_time > 40) {
      b->freq = (b->freq >> 1);
      if (b->freq == 0)
        b->freq = 1;
    }
  }
  bcache.aging_count++;
}

void
binit(void)
{
  struct buf *b;

  initlock(&bcache.lock, "bcache");

  // Create linked list of buffers
  bcache.head.prev = &bcache.head;
  bcache.head.next = &bcache.head;
  for (b = bcache.buf; b < bcache.buf + NBUF; b++) {
    b->next = bcache.head.next;
    b->prev = &bcache.head;
    initsleeplock(&b->lock, "buffer");
    bcache.head.next->prev = b;
    bcache.head.next = b;

    b->access_time = 0;
    b->freq = 0;
  }

  // Initialize LeCaR state
  bcache.logical_time = 1;
  bcache.policy = CACHE_POLICY_LECAR_A;
  bcache.w_lru = 500;
  bcache.w_lfu = 500;
  bcache.lcg_seed = 987654321;

  bcache.h_lru_ptr = 0;
  bcache.h_lru_len = 0;
  bcache.h_lfu_ptr = 0;
  bcache.h_lfu_len = 0;

  bcache.total_refs = 0;
  bcache.hits = 0;
  bcache.misses = 0;
  bcache.lru_evicts = 0;
  bcache.lfu_evicts = 0;
  bcache.hist_lru_hits = 0;
  bcache.hist_lfu_hits = 0;
  bcache.aging_count = 0;
}

// Look through buffer cache for block on device dev.
// If not found, allocate a buffer.
// In either case, return locked buffer.
static struct buf *
bget(uint dev, uint blockno)
{
  struct buf *b;
  struct buf *cand_lru = 0;
  struct buf *cand_lfu = 0;
  struct buf *victim = 0;

  acquire(&bcache.lock);

  bcache.total_refs++;
  bcache.logical_time++;

  // Step 1: Check if the block is already cached (Cache Hit)
  for (b = bcache.head.next; b != &bcache.head; b = b->next) {
    if (b->dev == dev && b->blockno == blockno) {
      b->refcnt++;
      b->access_time = bcache.logical_time;
      b->freq++;
      bcache.hits++;
      release(&bcache.lock);
      acquiresleep(&b->lock);
      return b;
    }
  }

  // Step 2: Cache Miss
  bcache.misses++;

  // If running LeCaR or LeCaR-A, process shadow history regret updates
  if (bcache.policy == CACHE_POLICY_LECAR || bcache.policy == CACHE_POLICY_LECAR_A) {
    if (check_and_remove_history(1, dev, blockno)) {
      // Regret on LRU: LRU had evicted this block!
      bcache.hist_lru_hits++;
      // Penalize LRU by multiplying by 0.95 (5% decay)
      bcache.w_lru = (bcache.w_lru * 95) / 100;
      if (bcache.w_lru < 50)
        bcache.w_lru = 50;
      bcache.w_lfu = 1000 - bcache.w_lru;
    }

    if (check_and_remove_history(0, dev, blockno)) {
      // Regret on LFU: LFU had evicted this block!
      bcache.hist_lfu_hits++;
      // Penalize LFU by multiplying by 0.95 (5% decay)
      bcache.w_lfu = (bcache.w_lfu * 95) / 100;
      if (bcache.w_lfu < 50)
        bcache.w_lfu = 50;
      bcache.w_lru = 1000 - bcache.w_lfu;
    }

    // Dynamic frequency aging is exclusive to our novel LeCaR-A contribution
    if (bcache.policy == CACHE_POLICY_LECAR_A) {
      if ((bcache.misses % AGING_INTERVAL) == 0) {
        lecar_frequency_aging();
      }
    }
  }

  // Step 3: Eviction Candidate Selection
  // Find candidate for LRU (smallest access_time with refcnt == 0)
  // Find candidate for LFU (smallest freq with refcnt == 0)
  for (b = bcache.head.next; b != &bcache.head; b = b->next) {
    if (b->refcnt == 0) {
      if (!cand_lru || b->access_time < cand_lru->access_time) {
        cand_lru = b;
      }
      if (!cand_lfu || b->freq < cand_lfu->freq ||
          (b->freq == cand_lfu->freq && b->access_time < cand_lfu->access_time)) {
        cand_lfu = b;
      }
    }
  }

  if (!cand_lru || !cand_lfu) {
    panic("bget: no buffers available");
  }

  // Step 4: Eviction Decision based on Policy
  if (bcache.policy == CACHE_POLICY_LRU) {
    victim = cand_lru;
    bcache.lru_evicts++;
  } else if (bcache.policy == CACHE_POLICY_LFU) {
    victim = cand_lfu;
    bcache.lfu_evicts++;
  } else {
    // CACHE_POLICY_LECAR or CACHE_POLICY_LECAR_A
    if (cand_lru == cand_lfu) {
      victim = cand_lru;
      bcache.lru_evicts++;
    } else {
      uint r = rand1000();
      if (r < bcache.w_lru) {
        victim = cand_lru;
        bcache.lru_evicts++;
        add_to_history(1, cand_lru->dev, cand_lru->blockno);
      } else {
        victim = cand_lfu;
        bcache.lfu_evicts++;
        add_to_history(0, cand_lfu->dev, cand_lfu->blockno);
      }
    }
  }

  // Record new block into victim buffer
  victim->dev = dev;
  victim->blockno = blockno;
  victim->valid = 0;
  victim->refcnt = 1;
  victim->access_time = bcache.logical_time;
  victim->freq = 1;

  release(&bcache.lock);
  acquiresleep(&victim->lock);
  return victim;
}

// Return a locked buf with the contents of the indicated block.
struct buf *
bread(uint dev, uint blockno)
{
  struct buf *b;

  b = bget(dev, blockno);
  if (!b->valid) {
    virtio_disk_rw(b, 0);
    b->valid = 1;
  }
  return b;
}

// Write b's contents to disk. Must be locked.
void
bwrite(struct buf *b)
{
  if (!holdingsleep(&b->lock))
    panic("bwrite");
  virtio_disk_rw(b, 1);
}

// Release a locked buffer.
void
brelse(struct buf *b)
{
  if (!holdingsleep(&b->lock))
    panic("brelse");

  releasesleep(&b->lock);

  acquire(&bcache.lock);
  b->refcnt--;
  if (b->refcnt == 0) {
    // Move to the head of the list
    b->next->prev = b->prev;
    b->prev->next = b->next;
    b->next = bcache.head.next;
    b->prev = &bcache.head;
    bcache.head.next->prev = b;
    bcache.head.next = b;
  }

  release(&bcache.lock);
}

void
bpin(struct buf *b)
{
  acquire(&bcache.lock);
  b->refcnt++;
  release(&bcache.lock);
}

void
bunpin(struct buf *b)
{
  acquire(&bcache.lock);
  b->refcnt--;
  release(&bcache.lock);
}

// System call helper: Change active cache policy and reset counters
int
set_cache_policy(int policy)
{
  if (policy < CACHE_POLICY_LRU || policy > CACHE_POLICY_LECAR_A)
    return -1;

  acquire(&bcache.lock);
  bcache.policy = policy;
  bcache.w_lru = 500;
  bcache.w_lfu = 500;
  bcache.total_refs = 0;
  bcache.hits = 0;
  bcache.misses = 0;
  bcache.lru_evicts = 0;
  bcache.lfu_evicts = 0;
  bcache.hist_lru_hits = 0;
  bcache.hist_lfu_hits = 0;
  bcache.aging_count = 0;
  bcache.h_lru_len = 0;
  bcache.h_lfu_len = 0;

  // Reset frequency counters on policy switch
  struct buf *b;
  for (b = bcache.buf; b < bcache.buf + NBUF; b++) {
    b->freq = 1;
  }

  release(&bcache.lock);

  return 0;
}

// System call helper: Copy live telemetry stats to user space
int
get_cache_stats(uint64 uaddr)
{
  struct cache_stat st;
  struct proc *p = myproc();

  acquire(&bcache.lock);
  st.policy = bcache.policy;
  st.total_refs = bcache.total_refs;
  st.hits = bcache.hits;
  st.misses = bcache.misses;
  if (bcache.total_refs > 0) {
    st.hit_ratio_pct = (bcache.hits * 1000) / bcache.total_refs;
  } else {
    st.hit_ratio_pct = 0;
  }
  st.w_lru = bcache.w_lru;
  st.w_lfu = bcache.w_lfu;
  st.lru_evicts = bcache.lru_evicts;
  st.lfu_evicts = bcache.lfu_evicts;
  st.hist_lru_hits = bcache.hist_lru_hits;
  st.hist_lfu_hits = bcache.hist_lfu_hits;
  st.aging_count = bcache.aging_count;
  release(&bcache.lock);

  if (copyout(p->pagetable, p->sz, uaddr, (char *)&st, sizeof(st)) < 0)
    return -1;

  return 0;
}
