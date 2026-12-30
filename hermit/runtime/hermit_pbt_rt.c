/*
 * Choice-tape property-based testing runtime for `hermit verify`.
 *
 * Linked only into ephemeral PBT binaries compiled with `-DHERMIT_PBT_RT`;
 * normal `hermit build` binaries never link this file.
 *
 * Each property run draws random values through a recorded choice tape.
 * On failure (a failed `assert` or division by zero), the runtime replays
 * the exact same property function while shrinking the recorded tape:
 * deleting slice elements, minimizing integers toward 0/lo, and simplifying
 * bytes toward readable ASCII characters. Preconditions (`requires`) and
 * struct invariants are enforced via `hermit_pbt_assume`, which discards
 * invalid inputs during both generation and shrinking.
 */

#include <inttypes.h>
#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define PBT_MAX_CHOICES 4096
#define PBT_ARENA_SIZE 65536
#define PBT_MAX_SHRINK_STEPS 2000

typedef enum {
  PBT_CH_U64 = 0,
  PBT_CH_I64 = 1,
  PBT_CH_BOOL = 2,
  PBT_CH_LEN = 3,
  PBT_CH_BYTE = 4,
} pbt_choice_kind;

typedef struct {
  pbt_choice_kind kind;
  uint64_t val;
  uint64_t lo;
  uint64_t hi;
} pbt_choice;

typedef struct {
  pbt_choice items[PBT_MAX_CHOICES];
  size_t len;
} pbt_tape;

typedef enum {
  PBT_MODE_RECORD = 0,
  PBT_MODE_REPLAY = 1,
} pbt_mode;

static uint64_t pbt_rng_state = 1;
static pbt_mode pbt_cur_mode = PBT_MODE_RECORD;
static pbt_tape pbt_cur_tape;
static pbt_tape pbt_replay_tape;
static size_t pbt_replay_pos = 0;

static uint8_t pbt_arena[PBT_ARENA_SIZE];
static size_t pbt_arena_pos = 0;
static const uint8_t *pbt_last_ptr = NULL;
static size_t pbt_last_len = 0;

static int pbt_in_try = 0;
static jmp_buf pbt_jmp;
static const char *pbt_fail_msg = "assertion failed";

static uint64_t pbt_next_u64(void) {
  uint64_t z = (pbt_rng_state += 0x9e3779b97f4a7c15ULL);
  z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
  z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
  return z ^ (z >> 31);
}

static uint64_t pbt_range_u64(uint64_t lo, uint64_t hi) {
  if (lo >= hi) {
    return lo;
  }
  uint64_t span = hi - lo;
  if (span == UINT64_MAX) {
    return pbt_next_u64();
  }
  return lo + (pbt_next_u64() % (span + 1));
}

static void pbt_record_choice(pbt_choice_kind kind, uint64_t val, uint64_t lo, uint64_t hi) {
  if (pbt_cur_tape.len < PBT_MAX_CHOICES) {
    pbt_choice *c = &pbt_cur_tape.items[pbt_cur_tape.len++];
    c->kind = kind;
    c->val = val;
    c->lo = lo;
    c->hi = hi;
  }
}

void hermit_pbt_on_fail(const char *msg) {
  if (pbt_in_try) {
    pbt_fail_msg = msg ? msg : "assertion failed";
    longjmp(pbt_jmp, 1);
  }
}

void hermit_pbt_assume(int32_t cond) {
  if (!cond && pbt_in_try) {
    longjmp(pbt_jmp, 2);
  }
}

uint8_t hermit_pbt_draw_bool(void) {
  uint64_t v = 0;
  if (pbt_cur_mode == PBT_MODE_REPLAY) {
    if (pbt_replay_pos < pbt_replay_tape.len) {
      v = pbt_replay_tape.items[pbt_replay_pos++].val & 1ULL;
    }
  } else {
    v = pbt_next_u64() & 1ULL;
  }
  pbt_record_choice(PBT_CH_BOOL, v, 0, 1);
  return (uint8_t)v;
}

uint64_t hermit_pbt_draw_u64(uint64_t lo, uint64_t hi) {
  uint64_t v = lo;
  if (pbt_cur_mode == PBT_MODE_REPLAY) {
    if (pbt_replay_pos < pbt_replay_tape.len) {
      v = pbt_replay_tape.items[pbt_replay_pos++].val;
      if (v < lo) v = lo;
      if (v > hi) v = hi;
    }
  } else if (lo < hi) {
    uint64_t bucket = pbt_next_u64() % 100;
    if (bucket < 45) {
      uint64_t cap = lo + 8;
      if (cap < lo || cap > hi) cap = hi;
      v = pbt_range_u64(lo, cap);
    } else if (bucket < 65) {
      uint64_t edges[8] = { lo, hi, lo + 1, hi - 1, 0, 1, 64, 128 };
      v = edges[pbt_next_u64() % 8];
      if (v < lo || v > hi) {
        v = pbt_range_u64(lo, hi);
      }
    } else if (bucket < 85) {
      uint64_t cap = lo + 1024;
      if (cap < lo || cap > hi) cap = hi;
      v = pbt_range_u64(lo, cap);
    } else {
      v = pbt_range_u64(lo, hi);
    }
  }
  pbt_record_choice(PBT_CH_U64, v, lo, hi);
  return v;
}

int64_t hermit_pbt_draw_i64(int64_t lo, int64_t hi) {
  int64_t v = lo;
  if (pbt_cur_mode == PBT_MODE_REPLAY) {
    if (pbt_replay_pos < pbt_replay_tape.len) {
      v = (int64_t)pbt_replay_tape.items[pbt_replay_pos++].val;
      if (v < lo) v = lo;
      if (v > hi) v = hi;
    }
  } else if (lo < hi) {
    uint64_t bucket = pbt_next_u64() % 100;
    if (bucket < 45) {
      int64_t slo = lo > -8 ? lo : -8;
      int64_t shi = hi < 8 ? hi : 8;
      if (slo <= shi) {
        uint64_t span = (uint64_t)shi - (uint64_t)slo;
        v = slo + (int64_t)(pbt_next_u64() % (span + 1));
      } else {
        uint64_t span = (uint64_t)hi - (uint64_t)lo;
        v = (int64_t)((uint64_t)lo + pbt_range_u64(0, span));
      }
    } else if (bucket < 65) {
      int64_t edges[7] = { 0, 1, -1, lo, hi, lo < INT64_MAX ? lo + 1 : lo, hi > INT64_MIN ? hi - 1 : hi };
      v = edges[pbt_next_u64() % 7];
      if (v < lo || v > hi) {
        uint64_t span = (uint64_t)hi - (uint64_t)lo;
        v = (int64_t)((uint64_t)lo + pbt_range_u64(0, span));
      }
    } else {
      uint64_t span = (uint64_t)hi - (uint64_t)lo;
      if (bucket < 85 && span > 2048) {
        int64_t slo = lo > -1024 ? lo : -1024;
        int64_t shi = hi < 1024 ? hi : 1024;
        if (slo <= shi) {
          uint64_t s2 = (uint64_t)shi - (uint64_t)slo;
          v = (int64_t)((uint64_t)slo + pbt_range_u64(0, s2));
        } else {
          v = (int64_t)((uint64_t)lo + pbt_range_u64(0, span));
        }
      } else {
        v = (int64_t)((uint64_t)lo + pbt_range_u64(0, span));
      }
    }
  }
  pbt_record_choice(PBT_CH_I64, (uint64_t)v, (uint64_t)lo, (uint64_t)hi);
  return v;
}

static uint8_t pbt_draw_byte_elem(void) {
  uint64_t v = 'a';
  if (pbt_cur_mode == PBT_MODE_REPLAY) {
    if (pbt_replay_pos < pbt_replay_tape.len) {
      v = pbt_replay_tape.items[pbt_replay_pos++].val & 0xffULL;
    }
  } else {
    uint64_t bucket = pbt_next_u64() % 100;
    if (bucket < 55) {
      v = 'a' + (pbt_next_u64() % 6); /* small alphabet encourages collisions */
    } else if (bucket < 80) {
      v = 32 + (pbt_next_u64() % 95); /* printable ASCII */
    } else if (bucket < 90) {
      static const uint8_t specials[6] = { '\n', '\t', '\r', '\\', '"', '_' };
      v = specials[pbt_next_u64() % 6];
    } else {
      v = pbt_next_u64() & 0xffULL;
    }
  }
  pbt_record_choice(PBT_CH_BYTE, v, 0, 255);
  return (uint8_t)v;
}

void hermit_pbt_draw_bytes_begin(void) {
  uint64_t len = 0;
  if (pbt_cur_mode == PBT_MODE_REPLAY) {
    if (pbt_replay_pos < pbt_replay_tape.len) {
      len = pbt_replay_tape.items[pbt_replay_pos++].val;
      if (len > 64) len = 64;
    }
  } else {
    uint64_t bucket = pbt_next_u64() % 100;
    if (bucket < 18) {
      len = 0;
    } else if (bucket < 60) {
      len = 1 + (pbt_next_u64() % 3);
    } else if (bucket < 88) {
      len = 1 + (pbt_next_u64() % 8);
    } else {
      len = 1 + (pbt_next_u64() % 16);
    }
  }
  pbt_record_choice(PBT_CH_LEN, len, 0, 64);

  if (pbt_arena_pos + len > PBT_ARENA_SIZE) {
    len = 0;
  }
  uint8_t *dst = &pbt_arena[pbt_arena_pos];
  for (uint64_t i = 0; i < len; i++) {
    dst[i] = pbt_draw_byte_elem();
  }
  pbt_arena_pos += (size_t)len;
  pbt_last_ptr = dst;
  pbt_last_len = (size_t)len;
}

const void *hermit_pbt_last_bytes_ptr(void) {
  return pbt_last_ptr ? (const void *)pbt_last_ptr : (const void *)pbt_arena;
}

size_t hermit_pbt_last_bytes_len(void) {
  return pbt_last_len;
}

static int pbt_exec_once(void (*step_fn)(void)) {
  pbt_arena_pos = 0;
  pbt_cur_tape.len = 0;
  pbt_in_try = 1;
  int rc = setjmp(pbt_jmp);
  if (rc == 0) {
    step_fn();
    pbt_in_try = 0;
    return 0;
  }
  pbt_in_try = 0;
  return rc;
}

static int pbt_try_candidate(void (*step_fn)(void), const pbt_tape *cand, pbt_tape *out_actual) {
  pbt_replay_tape = *cand;
  pbt_replay_pos = 0;
  pbt_cur_mode = PBT_MODE_REPLAY;
  int rc = pbt_exec_once(step_fn);
  if (rc == 1 && out_actual != NULL) {
    *out_actual = pbt_cur_tape;
  }
  return rc;
}

static int pbt_byte_rank(uint8_t b) {
  if (b == 'a') return 0;
  if (b == 'b') return 1;
  if (b >= 'a' && b <= 'z') return 2 + (b - 'a');
  if (b >= '0' && b <= '9') return 30 + (b - '0');
  if (b == 0) return 50;
  if (b >= 32 && b < 127) return 60 + b;
  return 200 + b;
}

static int pbt_shrink(void (*step_fn)(void), pbt_tape *best) {
  int steps = 0;
  int shrunk = 0;
  bool progress = true;

  while (progress && steps < PBT_MAX_SHRINK_STEPS) {
    progress = false;

    /* Pass 1: shrink recorded byte slices (empty, halves, single element deletion). */
    for (size_t i = 0; i < best->len && steps < PBT_MAX_SHRINK_STEPS; i++) {
      if (best->items[i].kind != PBT_CH_LEN || best->items[i].val == 0) {
        continue;
      }
      size_t slen = (size_t)best->items[i].val;
      if (i + 1 + slen > best->len) {
        continue;
      }

      /* Try empty slice first. */
      {
        pbt_tape cand = *best;
        cand.items[i].val = 0;
        memmove(&cand.items[i + 1], &cand.items[i + 1 + slen],
                (cand.len - (i + 1 + slen)) * sizeof(pbt_choice));
        cand.len -= slen;
        pbt_tape actual;
        steps++;
        if (pbt_try_candidate(step_fn, &cand, &actual) == 1) {
          *best = actual;
          shrunk++;
          progress = true;
          break;
        }
      }

      /* Try deleting half if len >= 2. */
      if (slen >= 2 && steps < PBT_MAX_SHRINK_STEPS) {
        size_t half = slen / 2;
        pbt_tape cand = *best;
        cand.items[i].val = slen - half;
        memmove(&cand.items[i + 1 + (slen - half)], &cand.items[i + 1 + slen],
                (cand.len - (i + 1 + slen)) * sizeof(pbt_choice));
        cand.len -= half;
        pbt_tape actual;
        steps++;
        if (pbt_try_candidate(step_fn, &cand, &actual) == 1) {
          *best = actual;
          shrunk++;
          progress = true;
          break;
        }
      }

      /* Try deleting each single byte. */
      bool deleted_one = false;
      for (size_t j = 0; j < slen && steps < PBT_MAX_SHRINK_STEPS; j++) {
        pbt_tape cand = *best;
        cand.items[i].val = slen - 1;
        size_t del_idx = i + 1 + j;
        memmove(&cand.items[del_idx], &cand.items[del_idx + 1],
                (cand.len - (del_idx + 1)) * sizeof(pbt_choice));
        cand.len -= 1;
        pbt_tape actual;
        steps++;
        if (pbt_try_candidate(step_fn, &cand, &actual) == 1) {
          *best = actual;
          shrunk++;
          progress = true;
          deleted_one = true;
          break;
        }
      }
      if (deleted_one) {
        break;
      }
    }
    if (progress) {
      continue;
    }

    /* Pass 2: minimize individual scalar choices. */
    for (size_t i = 0; i < best->len && steps < PBT_MAX_SHRINK_STEPS; i++) {
      pbt_choice ch = best->items[i];
      if (ch.kind == PBT_CH_BOOL) {
        if (ch.val != 0) {
          pbt_tape cand = *best;
          cand.items[i].val = 0;
          pbt_tape actual;
          steps++;
          if (pbt_try_candidate(step_fn, &cand, &actual) == 1) {
            *best = actual;
            shrunk++;
            progress = true;
          }
        }
      } else if (ch.kind == PBT_CH_BYTE) {
        uint8_t cur = (uint8_t)ch.val;
        int cur_rank = pbt_byte_rank(cur);
        static const uint8_t preferred[5] = { 'a', 'b', 'c', '0', 0 };
        for (int k = 0; k < 5 && steps < PBT_MAX_SHRINK_STEPS; k++) {
          uint8_t target = preferred[k];
          if (pbt_byte_rank(target) >= cur_rank) {
            continue;
          }
          pbt_tape cand = *best;
          cand.items[i].val = target;
          pbt_tape actual;
          steps++;
          if (pbt_try_candidate(step_fn, &cand, &actual) == 1) {
            *best = actual;
            shrunk++;
            progress = true;
            break;
          }
        }
      } else if (ch.kind == PBT_CH_U64) {
        uint64_t lo = ch.lo;
        uint64_t cur = ch.val;
        if (cur > lo) {
          /* Binary search down toward `lo`. */
          uint64_t low_ok = lo;
          uint64_t high_fail = cur;
          /* Quick check on `lo` first. */
          pbt_tape cand = *best;
          cand.items[i].val = lo;
          pbt_tape actual;
          steps++;
          if (pbt_try_candidate(step_fn, &cand, &actual) == 1) {
            *best = actual;
            shrunk++;
            progress = true;
          } else {
            while (low_ok + 1 < high_fail && steps < PBT_MAX_SHRINK_STEPS) {
              uint64_t mid = low_ok + (high_fail - low_ok) / 2;
              cand = *best;
              cand.items[i].val = mid;
              steps++;
              if (pbt_try_candidate(step_fn, &cand, &actual) == 1) {
                *best = actual;
                high_fail = mid;
                shrunk++;
                progress = true;
              } else {
                low_ok = mid;
              }
            }
          }
        }
      } else if (ch.kind == PBT_CH_I64) {
        int64_t lo = (int64_t)ch.lo;
        int64_t hi = (int64_t)ch.hi;
        int64_t cur = (int64_t)ch.val;
        int64_t target = 0;
        if (lo > 0) target = lo;
        else if (hi < 0) target = hi;
        if (cur != target) {
          pbt_tape cand = *best;
          cand.items[i].val = (uint64_t)target;
          pbt_tape actual;
          steps++;
          if (pbt_try_candidate(step_fn, &cand, &actual) == 1) {
            *best = actual;
            shrunk++;
            progress = true;
          } else {
            /* Binary search toward `target`. */
            int64_t ok_side = target;
            int64_t fail_side = cur;
            while (steps < PBT_MAX_SHRINK_STEPS) {
              int64_t diff = fail_side > ok_side
                ? (int64_t)(((uint64_t)fail_side - (uint64_t)ok_side) / 2)
                : -(int64_t)(((uint64_t)ok_side - (uint64_t)fail_side) / 2);
              if (diff == 0) {
                break;
              }
              int64_t mid = ok_side + diff;
              if (mid == fail_side || mid == ok_side) {
                break;
              }
              cand = *best;
              cand.items[i].val = (uint64_t)mid;
              steps++;
              if (pbt_try_candidate(step_fn, &cand, &actual) == 1) {
                *best = actual;
                fail_side = mid;
                shrunk++;
                progress = true;
              } else {
                ok_side = mid;
              }
            }
          }
        }
      }
    }
  }
  return shrunk;
}

int32_t hermit_pbt_run(const char *name_ptr, size_t name_len,
                       void (*step_fn)(void), void (*print_fn)(void),
                       uint64_t max_runs, uint64_t seed) {
  if (seed == 0) {
    seed = ((uint64_t)time(NULL) * 6364136223846793005ULL) ^ ((uint64_t)getpid() << 32) ^ 0x9e3779b97f4a7c15ULL;
    if (seed == 0) seed = 1;
  }
  pbt_rng_state = seed;

  uint64_t passed = 0;
  uint64_t discarded = 0;
  uint64_t max_attempts = max_runs * 12 + 100;
  bool failed = false;
  pbt_tape failing_tape;
  memset(&failing_tape, 0, sizeof(failing_tape));
  const char *saved_msg = "assertion failed";

  for (uint64_t attempt = 0; attempt < max_attempts && passed < max_runs; attempt++) {
    pbt_cur_mode = PBT_MODE_RECORD;
    int rc = pbt_exec_once(step_fn);
    if (rc == 0) {
      passed++;
    } else if (rc == 2) {
      discarded++;
    } else {
      failed = true;
      failing_tape = pbt_cur_tape;
      saved_msg = pbt_fail_msg;
      break;
    }
  }

  if (failed) {
    int shrunk_steps = pbt_shrink(step_fn, &failing_tape);
    /* Re-run once on the final shrunk tape to get its exact fail_msg. */
    pbt_try_candidate(step_fn, &failing_tape, NULL);
    saved_msg = pbt_fail_msg;

    printf("@HERMIT_PBT_FAIL\t%.*s\t%" PRIu64 "\t%d\t%s\n",
           (int)name_len, name_ptr, passed + 1, shrunk_steps, saved_msg);
    pbt_replay_tape = failing_tape;
    pbt_replay_pos = 0;
    pbt_arena_pos = 0;
    pbt_cur_mode = PBT_MODE_REPLAY;
    pbt_in_try = 0;
    print_fn();
    printf("@HERMIT_PBT_END\n");
    fflush(stdout);
    return 1;
  }

  if (passed == 0) {
    printf("@HERMIT_PBT_UNCHECKED\t%.*s\t%" PRIu64 "\n",
           (int)name_len, name_ptr, discarded);
    fflush(stdout);
    return 2;
  }

  printf("@HERMIT_PBT_PASS\t%.*s\t%" PRIu64 "\n",
         (int)name_len, name_ptr, passed);
  fflush(stdout);
  return 0;
}

void hermit_pbt_print_i64(const char *name_ptr, size_t name_len, int64_t val) {
  printf("    %.*s = %" PRId64 "\n", (int)name_len, name_ptr, val);
}

void hermit_pbt_print_u64(const char *name_ptr, size_t name_len, uint64_t val) {
  printf("    %.*s = %" PRIu64 "\n", (int)name_len, name_ptr, val);
}

void hermit_pbt_print_bool(const char *name_ptr, size_t name_len, uint8_t val) {
  printf("    %.*s = %s\n", (int)name_len, name_ptr, val ? "true" : "false");
}

void hermit_pbt_print_bytes(const char *name_ptr, size_t name_len,
                            const uint8_t *ptr, size_t len) {
  printf("    %.*s = \"", (int)name_len, name_ptr);
  for (size_t i = 0; i < len; i++) {
    uint8_t b = ptr[i];
    if (b == '\\') fputs("\\\\", stdout);
    else if (b == '"') fputs("\\\"", stdout);
    else if (b == '\n') fputs("\\n", stdout);
    else if (b == '\r') fputs("\\r", stdout);
    else if (b == '\t') fputs("\\t", stdout);
    else if (b >= 32 && b < 127) putchar((int)b);
    else printf("\\x%02x", (unsigned)b);
  }
  fputs("\"\n", stdout);
}

void hermit_pbt_print_raw(const char *ptr, size_t len) {
  if (len > 0 && ptr != NULL) {
    fwrite(ptr, 1, len, stdout);
  }
}

void hermit_pbt_print_i64_val(int64_t val) {
  printf("%" PRId64, val);
}

void hermit_pbt_print_u64_val(uint64_t val) {
  printf("%" PRIu64, val);
}

void hermit_pbt_print_bool_val(uint8_t val) {
  fputs(val ? "true" : "false", stdout);
}
