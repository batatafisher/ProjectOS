#include "commands.h"
#include <fs/pipe.h>
#include <fs/vfs.h>
#include <kernel/mmu.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <task/process.h>
#include <task/scheduler.h>
#include <task/task.h>

// NOTE: i did not write that code it was ai...

static int make_pipe(int fds[2]) {
  vfs_file_t *r = kcalloc(1, sizeof(vfs_file_t));
  vfs_file_t *w = kcalloc(1, sizeof(vfs_file_t));
  if (!r || !w) {
    kfree(r);
    kfree(w);
    return -ERROR_OUT_OF_MEMORY;
  }

  if (pipe_connect(r, w) < 0) {
    kfree(r);
    kfree(w);
    return -ERROR_OUT_OF_MEMORY;
  }

  int rfd = fd_install(r);
  if (rfd < 0) {
  close_pipe_and_free:
    kfree(((pipe_t *)r->priv)->buffer);
    kfree(r->priv);
    kfree(r);
    kfree(w);
    return rfd;
  }

  int wfd = fd_install(w);
  if (wfd < 0) {
    close(rfd);
    kfree(w);
    return wfd;
  }

  fds[0] = rfd;
  fds[1] = wfd;
  return 0;
}

/* ---------- Test 1: Large payload (> PIPE_SIZE) ---------- */
#define LARGE_BYTES 10000

typedef struct {
  int rfd;
  int wfd;
  volatile int done;
  volatile int ok;
} large_ctx_t;

static void large_writer(void *arg) {
  large_ctx_t *ctx = (large_ctx_t *)arg;
  uint8_t buf[256];
  size_t sent = 0;

  while (sent < LARGE_BYTES) {
    size_t chunk = LARGE_BYTES - sent;
    if (chunk > sizeof(buf))
      chunk = sizeof(buf);
    for (size_t i = 0; i < chunk; i++)
      buf[i] = (uint8_t)((sent + i) & 0xFF);

    int w = write(ctx->wfd, buf, chunk);
    if (w <= 0) {
      ctx->ok = 0;
      break;
    }
    sent += (size_t)w;
  }

  close(ctx->wfd);
  ctx->done++;
}

static void large_reader(void *arg) {
  large_ctx_t *ctx = (large_ctx_t *)arg;
  uint8_t buf[300];
  size_t recvd = 0;
  int r;

  while ((r = read(ctx->rfd, buf, sizeof(buf))) > 0) {
    for (int i = 0; i < r; i++) {
      if (buf[i] != (uint8_t)((recvd + i) & 0xFF)) {
        ctx->ok = 0;
      }
    }
    recvd += (size_t)r;
  }

  if (r != 0 || recvd != LARGE_BYTES)
    ctx->ok = 0;

  close(ctx->rfd);
  ctx->done++;
}

static int test_large_pipe(void) {
  int fds[2];
  if (make_pipe(fds) < 0) {
    printf("[FAIL] large_pipe: make_pipe failed\n");
    return 0;
  }

  large_ctx_t ctx = {.rfd = fds[0], .wfd = fds[1], .done = 0, .ok = 1};
  if (new_task(kernel_proc, large_writer, &ctx) < 0 ||
      new_task(kernel_proc, large_reader, &ctx) < 0) {
    printf("[FAIL] large_pipe: new_task failed\n");
    close(fds[0]);
    close(fds[1]);
    return 0;
  }

  while (ctx.done < 2)
    schedule();

  printf("[%s] large_pipe (%d bytes)\n", ctx.ok ? "PASS" : "FAIL", LARGE_BYTES);
  return ctx.ok;
}

/* ---------- Test 2: 5-stage pipeline (4 pipes, 5 tasks) ---------- */
#define CHAIN_BYTES 2000

typedef struct {
  int in_fd;
  int out_fd;
  volatile int *done;
  volatile int *ok;
} stage_ctx_t;

static void chain_source(void *arg) {
  stage_ctx_t *ctx = (stage_ctx_t *)arg;
  uint8_t buf[128];
  size_t sent = 0;

  while (sent < CHAIN_BYTES) {
    size_t chunk = CHAIN_BYTES - sent;
    if (chunk > sizeof(buf))
      chunk = sizeof(buf);
    for (size_t i = 0; i < chunk; i++)
      buf[i] = (uint8_t)((sent + i) & 0xFF);
    if (write(ctx->out_fd, buf, chunk) != (int)chunk)
      *(ctx->ok) = 0;
    sent += chunk;
  }

  close(ctx->out_fd);
  (*(ctx->done))++;
}

static void chain_relay(void *arg) {
  stage_ctx_t *ctx = (stage_ctx_t *)arg;
  uint8_t buf[97];
  int r;

  while ((r = read(ctx->in_fd, buf, sizeof(buf))) > 0) {
    for (int i = 0; i < r; i++)
      buf[i] = (uint8_t)(buf[i] + 1);
    if (write(ctx->out_fd, buf, (size_t)r) != r)
      *(ctx->ok) = 0;
  }
  if (r < 0)
    *(ctx->ok) = 0;

  close(ctx->in_fd);
  close(ctx->out_fd);
  (*(ctx->done))++;
}

static void chain_sink(void *arg) {
  stage_ctx_t *ctx = (stage_ctx_t *)arg;
  uint8_t buf[113];
  size_t recvd = 0;
  int r;

  while ((r = read(ctx->in_fd, buf, sizeof(buf))) > 0) {
    for (int i = 0; i < r; i++) {
      uint8_t expected = (uint8_t)(((recvd + i) + 3) & 0xFF);
      if (buf[i] != expected)
        *(ctx->ok) = 0;
    }
    recvd += (size_t)r;
  }
  if (r != 0 || recvd != CHAIN_BYTES)
    *(ctx->ok) = 0;

  close(ctx->in_fd);
  (*(ctx->done))++;
}

static int test_pipeline_chain(void) {
  int p[4][2];
  for (int i = 0; i < 4; i++) {
    if (make_pipe(p[i]) < 0) {
      printf("[FAIL] pipeline_chain: make_pipe %d failed\n", i);
      for (int j = 0; j < i; j++) {
        close(p[j][0]);
        close(p[j][1]);
      }
      return 0;
    }
  }

  volatile int done = 0;
  volatile int ok = 1;
  stage_ctx_t stages[5] = {
      {.in_fd = -1, .out_fd = p[0][1], .done = &done, .ok = &ok},
      {.in_fd = p[0][0], .out_fd = p[1][1], .done = &done, .ok = &ok},
      {.in_fd = p[1][0], .out_fd = p[2][1], .done = &done, .ok = &ok},
      {.in_fd = p[2][0], .out_fd = p[3][1], .done = &done, .ok = &ok},
      {.in_fd = p[3][0], .out_fd = -1, .done = &done, .ok = &ok},
  };

  new_task(kernel_proc, chain_source, &stages[0]);
  new_task(kernel_proc, chain_relay, &stages[1]);
  new_task(kernel_proc, chain_relay, &stages[2]);
  new_task(kernel_proc, chain_relay, &stages[3]);
  new_task(kernel_proc, chain_sink, &stages[4]);

  while (done < 5)
    schedule();

  printf("[%s] pipeline_chain (5 tasks, 4 pipes)\n", ok ? "PASS" : "FAIL");
  return ok;
}

/* ---------- Test 3: 6 concurrent pairs (12 tasks, 6 pipes) ---------- */
#define NUM_PAIRS 6
#define PAIR_BYTES 5000

typedef struct {
  int id;
  int rfd;
  int wfd;
  volatile int *done;
  volatile int *ok;
} pair_ctx_t;

static void pair_writer(void *arg) {
  pair_ctx_t *ctx = (pair_ctx_t *)arg;
  uint8_t buf[128];
  size_t sent = 0;

  while (sent < PAIR_BYTES) {
    size_t chunk = PAIR_BYTES - sent;
    if (chunk > sizeof(buf))
      chunk = sizeof(buf);
    for (size_t i = 0; i < chunk; i++)
      buf[i] = (uint8_t)((ctx->id * 37 + sent + i) & 0xFF);
    if (write(ctx->wfd, buf, chunk) != (int)chunk)
      *(ctx->ok) = 0;
    sent += chunk;
  }

  close(ctx->wfd);
  (*(ctx->done))++;
}

static void pair_reader(void *arg) {
  pair_ctx_t *ctx = (pair_ctx_t *)arg;
  uint8_t buf[173];
  size_t recvd = 0;
  int r;

  while ((r = read(ctx->rfd, buf, sizeof(buf))) > 0) {
    for (int i = 0; i < r; i++) {
      uint8_t expected = (uint8_t)((ctx->id * 37 + recvd + i) & 0xFF);
      if (buf[i] != expected)
        *(ctx->ok) = 0;
    }
    recvd += (size_t)r;
  }
  if (r != 0 || recvd != PAIR_BYTES)
    *(ctx->ok) = 0;

  close(ctx->rfd);
  (*(ctx->done))++;
}

static int test_concurrent_pairs(void) {
  int fds[NUM_PAIRS][2];
  for (int i = 0; i < NUM_PAIRS; i++) {
    if (make_pipe(fds[i]) < 0) {
      printf("[FAIL] concurrent_pairs: make_pipe %d failed\n", i);
      for (int j = 0; j < i; j++) {
        close(fds[j][0]);
        close(fds[j][1]);
      }
      return 0;
    }
  }

  volatile int done = 0;
  volatile int ok = 1;
  pair_ctx_t ctx[NUM_PAIRS];
  for (int i = 0; i < NUM_PAIRS; i++) {
    ctx[i].id = i + 1;
    ctx[i].rfd = fds[i][0];
    ctx[i].wfd = fds[i][1];
    ctx[i].done = &done;
    ctx[i].ok = &ok;
    new_task(kernel_proc, pair_writer, &ctx[i]);
    new_task(kernel_proc, pair_reader, &ctx[i]);
  }

  while (done < NUM_PAIRS * 2)
    schedule();

  printf("[%s] concurrent_pairs (%d tasks, %d pipes)\n", ok ? "PASS" : "FAIL",
         NUM_PAIRS * 2, NUM_PAIRS);
  return ok;
}

/* ---------- Test 4: EOF and BROKEN_PIPE ---------- */
static int test_pipe_errors(void) {
  int fds[2];
  uint8_t buf[8];
  int ok = 1;

  if (make_pipe(fds) < 0)
    return 0;
  close(fds[0]); // close reader first
  if (write(fds[1], (const uint8_t *)"hi", 2) != -BROKEN_PIPE)
    ok = 0;
  close(fds[1]);

  if (make_pipe(fds) < 0)
    return 0;
  close(fds[1]); // close writer first
  if (read(fds[0], buf, sizeof(buf)) != 0)
    ok = 0;
  close(fds[0]);

  printf("[%s] pipe_errors (EOF + BROKEN_PIPE)\n", ok ? "PASS" : "FAIL");
  return ok;
}

void test_tasks() {

  int passed = 0;
  passed += test_pipe_errors();
  passed += test_large_pipe();
  passed += test_pipeline_chain();
  passed += test_concurrent_pairs();

  printf("Summary: %d/4 pipe test suites passed.\n", passed);
}

/* ---------- Filesystem Tests ---------- */
#define FS_TEST_FILE "/fs_test.bin"
#define FS_TEST_BYTES 2500

static int fs_write_all(int fd, const uint8_t *buf, size_t len) {
  size_t off = 0;
  while (off < len) {
    int w = write(fd, buf + off, len - off);
    if (w <= 0)
      return -1;
    off += (size_t)w;
  }
  return 0;
}

static int test_fs_flags_and_truncate(void) {
  const char *path = "/fs_flags.txt";
  uint8_t buf[32];
  int ok = 1;

  unlink(path);

  int fd = open(path, O_CREATE | O_RDWR);
  if (fd < 0) {
    printf("[FAIL] fs_flags: O_CREATE open failed (%d)\n", fd);
    return 0;
  }
  if (write(fd, (const uint8_t *)"hello world", 11) != 11)
    ok = 0;
  close(fd);

  // O_RDONLY must reject write()
  fd = open(path, O_RDONLY);
  if (fd < 0) {
    ok = 0;
  } else {
    if (write(fd, (const uint8_t *)"x", 1) >= 0)
      ok = 0;
    int r = read(fd, buf, sizeof(buf) - 1);
    if (r != 11) {
      ok = 0;
    } else {
      buf[r] = '\0';
      if (strcmp((char *)buf, "hello world") != 0)
        ok = 0;
    }
    close(fd);
  }

  // O_WRONLY without O_TRUNC must overwrite in place, keeping length 11
  fd = open(path, O_WRONLY);
  if (fd < 0 || write(fd, (const uint8_t *)"HI", 2) != 2)
    ok = 0;
  if (fd >= 0)
    close(fd);

  fd = open(path, O_RDONLY);
  if (fd < 0) {
    ok = 0;
  } else {
    int r = read(fd, buf, sizeof(buf) - 1);
    if (r != 11) {
      ok = 0;
    } else {
      buf[r] = '\0';
      if (strcmp((char *)buf, "HIllo world") != 0)
        ok = 0;
    }
    close(fd);
  }

  // O_WRONLY | O_TRUNC must shrink to 2 bytes
  fd = open(path, O_WRONLY | O_TRUNC);
  if (fd < 0 || write(fd, (const uint8_t *)"ok", 2) != 2)
    ok = 0;
  if (fd >= 0)
    close(fd);

  fd = open(path, O_RDONLY);
  if (fd < 0) {
    ok = 0;
  } else {
    int r = read(fd, buf, sizeof(buf) - 1);
    if (r != 2 || buf[0] != 'o' || buf[1] != 'k')
      ok = 0;
    close(fd);
  }

  unlink(path);
  printf("[%s] fs_flags_and_truncate\n", ok ? "PASS" : "FAIL");
  return ok;
}

typedef struct {
  const char *path;
  size_t chunk_size;
  volatile int *done;
  volatile int *ok;
} fs_reader_ctx_t;

static void fs_concurrent_reader(void *arg) {
  fs_reader_ctx_t *ctx = (fs_reader_ctx_t *)arg;
  uint8_t buf[200];
  int fd = open(ctx->path, O_RDONLY);
  if (fd < 0) {
    *(ctx->ok) = 0;
    (*(ctx->done))++;
    return;
  }

  size_t recvd = 0;
  int r;
  while ((r = read(fd, buf, ctx->chunk_size)) > 0) {
    for (int i = 0; i < r; i++) {
      if (buf[i] != (uint8_t)((recvd + i) & 0xFF))
        *(ctx->ok) = 0;
    }
    recvd += (size_t)r;
  }

  if (r != 0 || recvd != FS_TEST_BYTES)
    *(ctx->ok) = 0;

  close(fd);
  (*(ctx->done))++;
}

static int test_fs_concurrent_read(void) {
  unlink(FS_TEST_FILE);

  int fd = open(FS_TEST_FILE, O_CREATE | O_WRONLY | O_TRUNC);
  if (fd < 0) {
    printf("[FAIL] fs_concurrent_read: open failed (%d)\n", fd);
    return 0;
  }

  uint8_t init_buf[250];
  size_t written = 0;
  while (written < FS_TEST_BYTES) {
    for (size_t i = 0; i < sizeof(init_buf); i++)
      init_buf[i] = (uint8_t)((written + i) & 0xFF);
    if (fs_write_all(fd, init_buf, sizeof(init_buf)) < 0) {
      close(fd);
      unlink(FS_TEST_FILE);
      printf("[FAIL] fs_concurrent_read: seed write failed\n");
      return 0;
    }
    written += sizeof(init_buf);
  }
  close(fd);

  volatile int done = 0;
  volatile int ok = 1;
  fs_reader_ctx_t r1 = {FS_TEST_FILE, 97, &done, &ok};
  fs_reader_ctx_t r2 = {FS_TEST_FILE, 173, &done, &ok};

  if (new_task(kernel_proc, fs_concurrent_reader, &r1) < 0 ||
      new_task(kernel_proc, fs_concurrent_reader, &r2) < 0) {
    unlink(FS_TEST_FILE);
    printf("[FAIL] fs_concurrent_read: new_task failed\n");
    return 0;
  }

  while (done < 2)
    schedule();

  unlink(FS_TEST_FILE);
  printf("[%s] fs_concurrent_read (2 tasks, %d bytes)\n", ok ? "PASS" : "FAIL",
         FS_TEST_BYTES);
  return ok;
}

typedef struct {
  const char *path;
  volatile int writer_done;
  volatile int reader_done;
  volatile int ok;
} fs_race_ctx_t;

static void fs_trunc_writer(void *arg) {
  fs_race_ctx_t *ctx = (fs_race_ctx_t *)arg;
  int fd = open(ctx->path, O_WRONLY | O_TRUNC);
  if (fd < 0) {
    ctx->ok = 0;
    ctx->writer_done = 1;
    return;
  }
  const char *msg = "NEW_DATA";
  if (write(fd, (const uint8_t *)msg, 8) != 8)
    ctx->ok = 0;
  close(fd);
  ctx->writer_done = 1;
}

static void fs_stale_reader(void *arg) {
  fs_race_ctx_t *ctx = (fs_race_ctx_t *)arg;
  int fd = open(ctx->path, O_RDONLY);
  if (fd < 0) {
    ctx->ok = 0;
    ctx->reader_done = 1;
    return;
  }

  // Wait until the other task truncates & overwrites the same file
  while (!ctx->writer_done)
    schedule();

  uint8_t buf[32];
  int r = read(fd, buf, sizeof(buf) - 1);
  if (r != 8) {
    ctx->ok = 0;
  } else {
    buf[r] = '\0';
    if (strcmp((char *)buf, "NEW_DATA") != 0)
      ctx->ok = 0;
  }

  close(fd);
  ctx->reader_done = 1;
}

static int test_fs_concurrent_open_write_read(void) {
  const char *path = "/fs_race.txt";
  unlink(path);

  int fd = open(path, O_CREATE | O_WRONLY | O_TRUNC);
  if (fd < 0 || write(fd, (const uint8_t *)"OLD_CONTENT_1234", 16) != 16) {
    if (fd >= 0)
      close(fd);
    unlink(path);
    printf("[FAIL] fs_stale_inode: seed failed\n");
    return 0;
  }
  close(fd);

  fs_race_ctx_t ctx = {
      .path = path, .writer_done = 0, .reader_done = 0, .ok = 1};
  new_task(kernel_proc, fs_stale_reader, &ctx);
  new_task(kernel_proc, fs_trunc_writer, &ctx);

  while (!ctx.reader_done || !ctx.writer_done)
    schedule();

  unlink(path);
  printf("[%s] fs_concurrent_open_write_read\n", ctx.ok ? "PASS" : "FAIL");
  return ctx.ok;
}

/* ---------- Test D: unlink + create (inode number reuse) ---------- */
static int test_fs_unlink_reuse(void) {
  const char *path = "/reuse.txt";
  uint8_t buf[32];
  int ok = 1;

  unlink(path);

  int fd = open(path, O_CREATE | O_WRONLY | O_TRUNC);
  if (fd < 0 || write(fd, (const uint8_t *)"OLD_DATA_1234", 13) != 13) {
    if (fd >= 0)
      close(fd);
    unlink(path);
    printf("[FAIL] fs_unlink_reuse: initial write failed\n");
    return 0;
  }
  close(fd);

  // Free the inode, then recreate so the same inode number is reused
  if (unlink(path) < 0)
    ok = 0;

  fd = open(path, O_CREATE | O_WRONLY | O_TRUNC);
  if (fd < 0 || write(fd, (const uint8_t *)"hi", 2) != 2) {
    if (fd >= 0)
      close(fd);
    unlink(path);
    printf("[FAIL] fs_unlink_reuse: second write failed\n");
    return 0;
  }
  close(fd);

  fd = open(path, O_RDONLY);
  if (fd < 0) {
    ok = 0;
  } else {
    int n = read(fd, buf, sizeof(buf) - 1);
    if (n != 2 || buf[0] != 'h' || buf[1] != 'i')
      ok = 0;
    close(fd);
  }

  unlink(path);
  printf("[%s] fs_unlink_reuse (inode reused, expected 2 bytes)\n",
         ok ? "PASS" : "FAIL");
  return ok;
}

/* ---------- Test E: 5 passes over 40 files (/c/00 .. /c/39) ---------- */
static int test_fs_icache_thrash(void) {
  int ok = 1;
  char nm[8] = "/c/00";

  mkdir("/c");
  for (int i = 0; i < 40; i++) {
    nm[3] = (char)('0' + i / 10);
    nm[4] = (char)('0' + i % 10);
    unlink(nm);
    if (create(nm) < 0)
      ok = 0;
  }

  for (int pass = 0; pass < 5; pass++) {
    for (int i = 0; i < 40; i++) {
      nm[3] = (char)('0' + i / 10);
      nm[4] = (char)('0' + i % 10);
      int h = open(nm, O_RDONLY);
      if (h < 0) {
        ok = 0;
      } else {
        close(h);
      }
    }
  }

  for (int i = 0; i < 40; i++) {
    nm[3] = (char)('0' + i / 10);
    nm[4] = (char)('0' + i % 10);
    unlink(nm);
  }
  rmdir("/c");

  printf("[%s] fs_icache_thrash (5 passes x 40 files)\n", ok ? "PASS" : "FAIL");
  return ok;
}

/* ---------- Test F: Referenced inode cannot be evicted ---------- */
static int test_fs_ref_no_evict(void) {
  const char *kept = "/ic_ref.txt";
  uint8_t buf[16];
  char nm[10] = "/r/00";
  int ok = 1;

  unlink(kept);
  int fd_seed = open(kept, O_CREATE | O_WRONLY | O_TRUNC);
  if (fd_seed < 0 || write(fd_seed, (const uint8_t *)"REFD_OK", 7) != 7) {
    if (fd_seed >= 0)
      close(fd_seed);
    unlink(kept);
    printf("[FAIL] fs_ref_no_evict: seed failed (%d)\n", fd_seed);
    return 0;
  }
  close(fd_seed);

  int fd_keep = open(kept, O_RDONLY);
  if (fd_keep < 0) {
    unlink(kept);
    printf("[FAIL] fs_ref_no_evict: open failed (%d)\n", fd_keep);
    return 0;
  }

  mkdir("/r");
  for (int i = 0; i < 35; i++) {
    nm[3] = (char)('0' + i / 10);
    nm[4] = (char)('0' + i % 10);
    unlink(nm);
    int fd = open(nm, O_CREATE | O_WRONLY | O_TRUNC);
    if (fd < 0) {
      printf("  [ERR] fs_ref_no_evict: churn open %s failed (%d)\n", nm, fd);
      ok = 0;
    } else {
      uint8_t tag = (uint8_t)('A' + (i % 26));
      int w = write(fd, &tag, 1);
      if (w != 1) {
        printf("  [ERR] fs_ref_no_evict: churn write %s returned %d\n", nm, w);
        ok = 0;
      }
      close(fd);
    }
  }

  int r = read(fd_keep, buf, sizeof(buf) - 1);
  if (r != 7) {
    printf("  [ERR] fs_ref_no_evict: kept read returned %d (expected 7)\n", r);
    ok = 0;
  } else {
    buf[r] = '\0';
    if (strcmp((char *)buf, "REFD_OK") != 0) {
      printf("  [ERR] fs_ref_no_evict: kept data '%s' != 'REFD_OK'\n",
             (char *)buf);
      ok = 0;
    }
  }
  close(fd_keep);

  for (int i = 0; i < 35; i++) {
    nm[3] = (char)('0' + i / 10);
    nm[4] = (char)('0' + i % 10);
    unlink(nm);
  }
  rmdir("/r");
  unlink(kept);

  printf("[%s] fs_ref_no_evict\n", ok ? "PASS" : "FAIL");
  return ok;
}

/* ---------- Test G: Multiple independent opens ---------- */
static int test_fs_multi_open_offsets(void) {
  const char *path = "/ic_multi.txt";
  uint8_t b1[8], b2[8];
  int ok = 1;

  unlink(path);
  int fd = open(path, O_CREATE | O_WRONLY | O_TRUNC);
  if (fd < 0 || write(fd, (const uint8_t *)"ABCDEF", 6) != 6) {
    if (fd >= 0)
      close(fd);
    unlink(path);
    printf("[FAIL] fs_multi_open_offsets: seed failed (%d)\n", fd);
    return 0;
  }
  close(fd);

  int fd1 = open(path, O_RDONLY);
  int fd2 = open(path, O_RDONLY);
  if (fd1 < 0 || fd2 < 0) {
    if (fd1 >= 0)
      close(fd1);
    if (fd2 >= 0)
      close(fd2);
    unlink(path);
    printf("[FAIL] fs_multi_open_offsets: open failed (fd1=%d fd2=%d)\n", fd1,
           fd2);
    return 0;
  }

  int r1 = read(fd1, b1, 3);
  if (r1 != 3 || b1[0] != 'A' || b1[1] != 'B' || b1[2] != 'C') {
    printf("  [ERR] fs_multi_open_offsets: fd1 first read returned %d\n", r1);
    ok = 0;
  }
  int r2 = read(fd2, b2, 3);
  if (r2 != 3 || b2[0] != 'A' || b2[1] != 'B' || b2[2] != 'C') {
    printf("  [ERR] fs_multi_open_offsets: fd2 first read returned %d\n", r2);
    ok = 0;
  }
  int r3 = read(fd1, b1, 3);
  if (r3 != 3 || b1[0] != 'D' || b1[1] != 'E' || b1[2] != 'F') {
    printf("  [ERR] fs_multi_open_offsets: fd1 second read returned %d\n", r3);
    ok = 0;
  }

  close(fd1);
  close(fd2);
  unlink(path);

  printf("[%s] fs_multi_open_offsets\n", ok ? "PASS" : "FAIL");
  return ok;
}

/* ---------- Test H: Cache/fd saturation with every entry referenced ----------
 */
#define SAT_TRY 40
static int test_fs_cache_saturation(void) {
  int fds[SAT_TRY];
  int opened = 0;
  int ok = 1;
  char nm[10] = "/s/00";

  mkdir("/s");
  for (int i = 0; i < SAT_TRY; i++) {
    nm[3] = (char)('0' + i / 10);
    nm[4] = (char)('0' + i % 10);
    unlink(nm);
    int fd = open(nm, O_CREATE | O_WRONLY | O_TRUNC);
    if (fd < 0) {
      printf("  [ERR] fs_cache_saturation: seed open %s failed (%d)\n", nm, fd);
      ok = 0;
      break;
    }
    uint8_t v = (uint8_t)(0x40 + i);
    if (write(fd, &v, 1) != 1) {
      printf("  [ERR] fs_cache_saturation: seed write %s failed\n", nm);
      ok = 0;
    }
    close(fd);
  }

  for (int i = 0; i < SAT_TRY; i++) {
    nm[3] = (char)('0' + i / 10);
    nm[4] = (char)('0' + i % 10);
    int fd = open(nm, O_RDONLY);
    if (fd < 0)
      break;
    fds[opened++] = fd;
  }

  if (opened == 0 || opened == SAT_TRY) {
    printf("  [ERR] fs_cache_saturation: unexpected opened count %d\n", opened);
    ok = 0;
  }

  for (int i = 0; i < opened; i++) {
    uint8_t v = 0;
    int r = read(fds[i], &v, 1);
    if (r != 1 || v != (uint8_t)(0x40 + i)) {
      printf(
          "  [ERR] fs_cache_saturation: fd[%d] read=%d val=0x%x (exp 0x%x)\n",
          i, r, v, 0x40 + i);
      ok = 0;
    }
    close(fds[i]);
  }

  for (int i = 0; i < SAT_TRY; i++) {
    nm[3] = (char)('0' + i / 10);
    nm[4] = (char)('0' + i % 10);
    unlink(nm);
  }
  rmdir("/s");

  printf("[%s] fs_cache_saturation (held %d open)\n", ok ? "PASS" : "FAIL",
         opened);
  return ok;
}

/* ---------- Test I: Unlink while open ---------- */
static int test_fs_unlink_while_open(void) {
  const char *path = "/ic_unlink.txt";
  const char *reclaim = "/ic_reclaim.txt";
  uint8_t buf[16];
  int ok = 1;

  unlink(path);
  unlink(reclaim);

  int fd = open(path, O_CREATE | O_WRONLY | O_TRUNC);
  if (fd < 0 || write(fd, (const uint8_t *)"HELLO", 5) != 5) {
    if (fd >= 0)
      close(fd);
    unlink(path);
    printf("[FAIL] fs_unlink_while_open: seed failed (%d)\n", fd);
    return 0;
  }
  close(fd);

  fd = open(path, O_RDWR);
  if (fd < 0) {
    unlink(path);
    printf("[FAIL] fs_unlink_while_open: open O_RDWR failed (%d)\n", fd);
    return 0;
  }

  int u = unlink(path);
  if (u < 0) {
    printf("  [ERR] fs_unlink_while_open: unlink while open failed (%d)\n", u);
    ok = 0;
  }

  int gone = open(path, O_RDONLY);
  if (gone >= 0) {
    printf("  [ERR] fs_unlink_while_open: path still openable after unlink "
           "(fd=%d)\n",
           gone);
    close(gone);
    ok = 0;
  }

  int r = read(fd, buf, 3);
  if (r != 3 || buf[0] != 'H' || buf[1] != 'E' || buf[2] != 'L') {
    printf(
        "  [ERR] fs_unlink_while_open: read on open unlinked fd returned %d\n",
        r);
    ok = 0;
  }

  int w = write(fd, (const uint8_t *)"P!", 2);
  if (w != 2) {
    printf(
        "  [ERR] fs_unlink_while_open: write on open unlinked fd returned %d\n",
        w);
    ok = 0;
  }

  close(fd);

  int fd_new = open(reclaim, O_CREATE | O_RDWR | O_TRUNC);
  if (fd_new < 0) {
    printf("  [ERR] fs_unlink_while_open: open reclaim file failed (%d)\n",
           fd_new);
    ok = 0;
  } else {
    int rr = read(fd_new, buf, sizeof(buf));
    if (rr != 0) {
      printf(
          "  [ERR] fs_unlink_while_open: new file not empty (read %d bytes)\n",
          rr);
      ok = 0;
    }
    close(fd_new);
    unlink(reclaim);
  }

  printf("[%s] fs_unlink_while_open\n", ok ? "PASS" : "FAIL");
  return ok;
}

void test_fs(void) {
  int passed = 0;
  passed += test_fs_flags_and_truncate();
  passed += test_fs_concurrent_read();
  passed += test_fs_concurrent_open_write_read();
  passed += test_fs_unlink_reuse();
  passed += test_fs_icache_thrash();
  passed += test_fs_ref_no_evict();
  passed += test_fs_multi_open_offsets();
  passed += test_fs_cache_saturation();
  passed += test_fs_unlink_while_open();
  printf("Summary: %d/9 fs test suites passed.\n", passed);
}

void test(char *args[], int argc) {
  if (argc != 1) {
    printf("USAGE: test [tasks|fs]\n");
  } else if (strcmp("tasks", args[0]) == 0) {
    test_tasks();
  } else if (strcmp("fs", args[0]) == 0) {
    test_fs();
  } else {
    printf("USAGE: test [tasks|fs]\n");
  }
}
