#include "commands.h"
#include <fs/pipe.h>
#include <fs/vfs.h>
#include <kernel/elf.h>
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

/* ---------- Test C (Hardened): Forced open -> O_TRUNC -> read overlap
 * ---------- */
typedef struct {
  const char *path;
  volatile int reader_opened;
  volatile int writer_done;
  volatile int reader_done;
  volatile int ok;
} fs_race_ctx_t;

static void fs_trunc_writer(void *arg) {
  fs_race_ctx_t *ctx = (fs_race_ctx_t *)arg;
  while (!ctx->reader_opened)
    schedule();

  int fd = open(ctx->path, O_WRONLY | O_TRUNC);
  if (fd < 0) {
    printf("  [ERR] fs_race: writer open O_TRUNC failed (%d)\n", fd);
    ctx->ok = 0;
    ctx->writer_done = 1;
    return;
  }
  const char *msg = "NEW_DATA";
  int w = write(fd, (const uint8_t *)msg, 8);
  if (w != 8) {
    printf("  [ERR] fs_race: writer write returned %d\n", w);
    ctx->ok = 0;
  }
  close(fd);
  ctx->writer_done = 1;
}

static void fs_stale_reader(void *arg) {
  fs_race_ctx_t *ctx = (fs_race_ctx_t *)arg;
  int fd = open(ctx->path, O_RDONLY);
  if (fd < 0) {
    printf("  [ERR] fs_race: reader open failed (%d)\n", fd);
    ctx->ok = 0;
    ctx->reader_opened = 1;
    ctx->reader_done = 1;
    return;
  }
  ctx->reader_opened = 1;

  while (!ctx->writer_done)
    schedule();

  uint8_t buf[32];
  int r = read(fd, buf, sizeof(buf) - 1);
  if (r != 8) {
    printf("  [ERR] fs_race: reader got %d bytes (expected 8)\n", r);
    ctx->ok = 0;
  } else {
    buf[r] = '\0';
    if (strcmp((char *)buf, "NEW_DATA") != 0) {
      printf("  [ERR] fs_race: reader got '%s' (expected 'NEW_DATA')\n",
             (char *)buf);
      ctx->ok = 0;
    }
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
    printf("[FAIL] fs_concurrent_open_write_read: seed failed\n");
    return 0;
  }
  close(fd);

  fs_race_ctx_t ctx = {.path = path,
                       .reader_opened = 0,
                       .writer_done = 0,
                       .reader_done = 0,
                       .ok = 1};
  new_task(kernel_proc, fs_stale_reader, &ctx);
  new_task(kernel_proc, fs_trunc_writer, &ctx);

  while (!ctx.reader_done || !ctx.writer_done)
    schedule();

  unlink(path);
  printf("[%s] fs_concurrent_open_write_read\n", ctx.ok ? "PASS" : "FAIL");
  return ctx.ok;
}

/* ---------- Test H (Hardened): Saturation + slot release/re-open ---------- */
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
      printf("  [ERR] fs_sat: seed open %s failed (%d)\n", nm, fd);
      ok = 0;
      break;
    }
    uint8_t v = (uint8_t)(0x40 + i);
    if (write(fd, &v, 1) != 1)
      ok = 0;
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
    printf("  [ERR] fs_sat: unexpected opened=%d\n", opened);
    ok = 0;
  }

  // Opening one more while saturated must fail cleanly
  int extra = open("/s/00", O_RDONLY);
  if (extra >= 0) {
    printf("  [ERR] fs_sat: extra open succeeded unexpectedly (%d)\n", extra);
    close(extra);
    ok = 0;
  }

  // Free one slot and verify we can immediately open another file
  if (opened > 0) {
    close(fds[opened - 1]);
    fds[opened - 1] = open("/s/00", O_RDONLY);
    if (fds[opened - 1] < 0) {
      printf("  [ERR] fs_sat: re-open after close failed (%d)\n",
             fds[opened - 1]);
      ok = 0;
      opened--;
    } else {
      uint8_t v = 0;
      if (read(fds[opened - 1], &v, 1) != 1 || v != 0x40) {
        printf("  [ERR] fs_sat: re-opened fd read wrong byte 0x%x\n", v);
        ok = 0;
      }
    }
  }

  for (int i = 0; i < opened - 1; i++) {
    uint8_t v = 0;
    int r = read(fds[i], &v, 1);
    if (r != 1 || v != (uint8_t)(0x40 + i)) {
      printf("  [ERR] fs_sat: fd[%d] read=%d val=0x%x (exp 0x%x)\n", i, r, v,
             0x40 + i);
      ok = 0;
    }
    close(fds[i]);
  }
  if (opened > 0)
    close(fds[opened - 1]);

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

/* ---------- Test I (Hardened): 2 open fds + unlink + recreate same name
 * ---------- */
static int test_fs_unlink_while_open(void) {
  const char *path = "/ic_unlink.txt";
  uint8_t buf[32];
  int ok = 1;

  unlink(path);

  int fd_seed = open(path, O_CREATE | O_WRONLY | O_TRUNC);
  if (fd_seed < 0 || write(fd_seed, (const uint8_t *)"HELLO", 5) != 5) {
    if (fd_seed >= 0)
      close(fd_seed);
    unlink(path);
    printf("[FAIL] fs_unlink_while_open: seed failed\n");
    return 0;
  }
  close(fd_seed);

  int fd1 = open(path, O_RDWR);
  int fd2 = open(path, O_RDONLY);
  if (fd1 < 0 || fd2 < 0) {
    if (fd1 >= 0)
      close(fd1);
    if (fd2 >= 0)
      close(fd2);
    unlink(path);
    printf("[FAIL] fs_unlink_while_open: open failed (%d, %d)\n", fd1, fd2);
    return 0;
  }

  int u = unlink(path);
  if (u < 0) {
    printf("  [ERR] fs_unlink_while_open: unlink failed (%d)\n", u);
    ok = 0;
  }

  // Recreate the SAME path with different data while fd1 & fd2 stay open
  int fd_new = open(path, O_CREATE | O_RDWR | O_TRUNC);
  if (fd_new < 0 || write(fd_new, (const uint8_t *)"BRAND_NEW", 9) != 9) {
    printf("  [ERR] fs_unlink_while_open: recreate same path failed (%d)\n",
           fd_new);
    ok = 0;
  }
  if (fd_new >= 0)
    close(fd_new);

  // fd1 writes "P!" at offset 0 -> "P!LLO", fd2 must still see old unlinked
  // inode
  int w = write(fd1, (const uint8_t *)"P!", 2);
  if (w != 2) {
    printf("  [ERR] fs_unlink_while_open: write on unlinked fd1 returned %d\n",
           w);
    ok = 0;
  }
  close(fd1); // fd2 is still open, so unlinked inode must NOT be freed yet

  int r2 = read(fd2, buf, sizeof(buf) - 1);
  if (r2 != 5 || memcmp(buf, "P!LLO", 5) != 0) {
    printf("  [ERR] fs_unlink_while_open: fd2 read %d bytes (exp 5 'P!LLO')\n",
           r2);
    ok = 0;
  }
  close(fd2); // last ref dropped -> now unlinked inode reclaims

  // Verify the new file at `path` was untouched by fd1/fd2
  fd_new = open(path, O_RDONLY);
  if (fd_new < 0) {
    printf("  [ERR] fs_unlink_while_open: reopen new path failed (%d)\n",
           fd_new);
    ok = 0;
  } else {
    int rn = read(fd_new, buf, sizeof(buf) - 1);
    if (rn != 9 || memcmp(buf, "BRAND_NEW", 9) != 0) {
      printf("  [ERR] fs_unlink_while_open: new path corrupted (rn=%d)\n", rn);
      ok = 0;
    }
    close(fd_new);
  }

  unlink(path);
  printf("[%s] fs_unlink_while_open\n", ok ? "PASS" : "FAIL");
  return ok;
}

/* ---------- Test J (Hardened): Multi-block ref survives update + churn
 * ---------- */
#define REF_UPD_BYTES 2500
static int test_fs_ref_survives_update(void) {
  const char *kept = "/ic_keep_update.txt";
  const char *churn_dir = "/ku";
  char nm[12] = "/ku/00";
  uint8_t payload[250];
  uint8_t buf[250];
  int ok = 1;

  unlink(kept);
  mkdir(churn_dir);

  int seed = open(kept, O_CREATE | O_WRONLY | O_TRUNC);
  if (seed < 0)
    return 0;
  memset(payload, 'X', sizeof(payload));
  for (int b = 0; b < 10; b++) {
    if (write(seed, payload, sizeof(payload)) != sizeof(payload))
      ok = 0;
  }
  close(seed);

  int fd_keep = open(kept, O_RDONLY);
  int fd_update = open(kept, O_WRONLY);
  if (fd_keep < 0 || fd_update < 0) {
    ok = 0;
    goto cleanup;
  }

  for (int b = 0; b < 10; b++) {
    for (size_t i = 0; i < sizeof(payload); i++)
      payload[i] = (uint8_t)((b * 250 + i) & 0xFF);
    if (write(fd_update, payload, sizeof(payload)) != sizeof(payload))
      ok = 0;
  }
  close(fd_update);
  fd_update = -1;

  for (int i = 0; i < 40; i++) {
    nm[4] = (char)('0' + i / 10);
    nm[5] = (char)('0' + i % 10);
    int fd = open(nm, O_CREATE | O_WRONLY | O_TRUNC);
    if (fd < 0) {
      ok = 0;
      continue;
    }
    uint8_t tag = (uint8_t)i;
    if (write(fd, &tag, 1) != 1)
      ok = 0;
    close(fd);
  }

  size_t recvd = 0;
  int r;
  while ((r = read(fd_keep, buf, sizeof(buf))) > 0) {
    for (int i = 0; i < r; i++) {
      if (buf[i] != (uint8_t)((recvd + i) & 0xFF))
        ok = 0;
    }
    recvd += (size_t)r;
  }
  if (r != 0 || recvd != REF_UPD_BYTES) {
    printf("  [ERR] fs_ref_survives_update: recvd=%d (exp %d)\n", (int)recvd,
           REF_UPD_BYTES);
    ok = 0;
  }

cleanup:
  if (fd_keep >= 0)
    close(fd_keep);
  if (fd_update >= 0)
    close(fd_update);
  for (int i = 0; i < 40; i++) {
    nm[4] = (char)('0' + i / 10);
    nm[5] = (char)('0' + i % 10);
    unlink(nm);
  }
  rmdir(churn_dir);
  unlink(kept);

  printf("[%s] fs_ref_survives_update\n", ok ? "PASS" : "FAIL");
  return ok;
}

/* ---------- Test K: Directory guards & invalid ops ---------- */
static int test_fs_boundaries_and_guards(void) {
  int ok = 1;
  uint8_t buf[8];

  mkdir("/gdir");
  int fd = open("/gdir/child", O_CREATE | O_WRONLY | O_TRUNC);
  if (fd >= 0)
    close(fd);

  // rmdir on non-empty dir must fail
  if (rmdir("/gdir") >= 0) {
    printf("  [ERR] fs_guards: rmdir on non-empty dir succeeded\n");
    ok = 0;
  }

  // unlink on a directory must fail
  if (unlink("/gdir") >= 0) {
    printf("  [ERR] fs_guards: unlink on directory succeeded\n");
    ok = 0;
  }

  // read/write on an opened directory must fail (or open O_WRONLY must fail)
  int dfd = open("/gdir", O_RDONLY);
  if (dfd >= 0) {
    if (read(dfd, buf, sizeof(buf)) >= 0) {
      printf("  [ERR] fs_guards: read on directory succeeded\n");
      ok = 0;
    }
    close(dfd);
  }

  unlink("/gdir/child");
  if (rmdir("/gdir") < 0) {
    printf("  [ERR] fs_guards: rmdir on empty dir failed\n");
    ok = 0;
  }

  printf("[%s] fs_boundaries_and_guards\n", ok ? "PASS" : "FAIL");
  return ok;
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

/* ---------- Brutal 1: Exact 12-block limit (12,288B) + overflow + partial
 * overwrite ---------- */
static int test_brutal_max_file_and_partial(void) {
  const char *path = "/max12k.bin";
  uint8_t chunk[777];
  uint8_t rbuf[512];
  int ok = 1;

  unlink(path);
  int fd = open(path, O_CREATE | O_WRONLY | O_TRUNC);
  if (fd < 0) {
    printf("[FAIL] brutal_max_file: open failed (%d)\n", fd);
    return 0;
  }

  // Write exact max size: 12 * 1024 = 12288 bytes in unaligned 777-byte chunks
  size_t total = 0;
  while (total < 12288) {
    size_t n = 12288 - total;
    if (n > sizeof(chunk))
      n = sizeof(chunk);
    for (size_t i = 0; i < n; i++)
      chunk[i] = (uint8_t)(((total + i) * 7 + 3) & 0xFF);

    int w = write(fd, chunk, n);
    if (w != (int)n) {
      printf("  [ERR] brutal_max_file: write at %d returned %d (exp %d)\n",
             (int)total, w, (int)n);
      ok = 0;
      break;
    }
    total += (size_t)w;
  }

  // Attempting 1 byte past 12 blocks MUST fail without corrupting the file
  uint8_t extra = 0xAA;
  int w_over = write(fd, &extra, 1);
  if (w_over >= 0) {
    printf("  [ERR] brutal_max_file: write past 12 blocks succeeded (%d)\n",
           w_over);
    ok = 0;
  }
  close(fd);

  // Partial overwrite at offset 0 (no O_TRUNC) must preserve bytes 10..12287
  fd = open(path, O_WRONLY);
  if (fd < 0 || write(fd, (const uint8_t *)"OVERWRITE!", 10) != 10) {
    printf("  [ERR] brutal_max_file: partial overwrite failed\n");
    ok = 0;
  }
  if (fd >= 0)
    close(fd);

  // Verify all 12288 bytes
  fd = open(path, O_RDONLY);
  if (fd < 0) {
    ok = 0;
  } else {
    size_t recvd = 0;
    int r;
    while ((r = read(fd, rbuf, sizeof(rbuf))) > 0) {
      for (int i = 0; i < r; i++) {
        size_t pos = recvd + (size_t)i;
        uint8_t exp = (pos < 10) ? (uint8_t)("OVERWRITE!"[pos])
                                 : (uint8_t)((pos * 7 + 3) & 0xFF);
        if (rbuf[i] != exp) {
          printf("  [ERR] brutal_max_file: mismatch at byte %d (got 0x%x exp "
                 "0x%x)\n",
                 (int)pos, rbuf[i], exp);
          ok = 0;
          break;
        }
      }
      if (!ok)
        break;
      recvd += (size_t)r;
    }
    if (recvd != 12288) {
      printf("  [ERR] brutal_max_file: total read %d (exp 12288)\n",
             (int)recvd);
      ok = 0;
    }
    close(fd);
  }

  unlink(path);
  printf("[%s] brutal_max_file_and_partial\n", ok ? "PASS" : "FAIL");
  return ok;
}

/* ---------- Brutal 2: Directory block overflow (>1024B) + fragmentation
 * ---------- */
static int test_brutal_dir_overflow(void) {
  int ok = 1;
  char nm[16];

  mkdir("/b");
  // 100 entries x 16 bytes = 1600 bytes -> forces directory into block #2
  for (int i = 0; i < 100; i++) {
    nm[0] = '/';
    nm[1] = 'b';
    nm[2] = '/';
    nm[3] = 'f';
    nm[4] = '_';
    nm[5] = (char)('0' + (i / 100));
    nm[6] = (char)('0' + ((i / 10) % 10));
    nm[7] = (char)('0' + (i % 10));
    nm[8] = '\0';
    unlink(nm);
    int fd = open(nm, O_CREATE | O_WRONLY | O_TRUNC);
    if (fd < 0) {
      printf("  [ERR] brutal_dir: create %s failed (%d)\n", nm, fd);
      ok = 0;
      break;
    }
    uint8_t v = (uint8_t)i;
    if (write(fd, &v, 1) != 1)
      ok = 0;
    close(fd);
  }

  // Unlink every even file to fragment rec_len across both directory blocks
  for (int i = 0; i < 100; i += 2) {
    nm[5] = (char)('0' + (i / 100));
    nm[6] = (char)('0' + ((i / 10) % 10));
    nm[7] = (char)('0' + (i % 10));
    if (unlink(nm) < 0) {
      printf("  [ERR] brutal_dir: unlink %s failed\n", nm);
      ok = 0;
    }
  }

  // Re-create 25 of them into the fragmented slots
  for (int i = 0; i < 50; i += 2) {
    nm[5] = (char)('0' + (i / 100));
    nm[6] = (char)('0' + ((i / 10) % 10));
    nm[7] = (char)('0' + (i % 10));
    int fd = open(nm, O_CREATE | O_WRONLY | O_TRUNC);
    if (fd < 0) {
      printf("  [ERR] brutal_dir: recreate %s failed (%d)\n", nm, fd);
      ok = 0;
    } else {
      uint8_t v = (uint8_t)(i ^ 0x55);
      if (write(fd, &v, 1) != 1)
        ok = 0;
      close(fd);
    }
  }

  // Verify odd files are untouched and recreated even files have new data
  for (int i = 0; i < 100; i++) {
    nm[5] = (char)('0' + (i / 100));
    nm[6] = (char)('0' + ((i / 10) % 10));
    nm[7] = (char)('0' + (i % 10));
    if (i >= 50 && (i % 2 == 0))
      continue;
    int fd = open(nm, O_RDONLY);
    uint8_t v = 0;
    uint8_t exp = (i % 2 == 0) ? (uint8_t)(i ^ 0x55) : (uint8_t)i;
    if (fd < 0 || read(fd, &v, 1) != 1 || v != exp) {
      printf("  [ERR] brutal_dir: verify %s failed (fd=%d v=0x%x exp=0x%x)\n",
             nm, fd, v, exp);
      ok = 0;
    }
    if (fd >= 0)
      close(fd);
  }

  for (int i = 0; i < 100; i++) {
    nm[5] = (char)('0' + (i / 100));
    nm[6] = (char)('0' + ((i / 10) % 10));
    nm[7] = (char)('0' + (i % 10));
    unlink(nm);
  }
  if (rmdir("/b") < 0) {
    printf("  [ERR] brutal_dir: rmdir /b failed after cleanup\n");
    ok = 0;
  }

  printf("[%s] brutal_dir_overflow\n", ok ? "PASS" : "FAIL");
  return ok;
}

/* ---------- Brutal 3: 4 concurrent tasks hammering same dir + ATA ----------
 */
typedef struct {
  int id;
  volatile int *done;
  volatile int *ok;
} hammer_ctx_t;

static void fs_hammer_worker(void *arg) {
  hammer_ctx_t *ctx = (hammer_ctx_t *)arg;
  char path[16] = "/hm/t0_0";
  uint8_t wbuf[2000];
  uint8_t rbuf[512];

  path[5] = (char)('0' + ctx->id);

  for (int round = 0; round < 6; round++) {
    path[7] = (char)('0' + round);
    unlink(path);

    int fd = open(path, O_CREATE | O_WRONLY | O_TRUNC);
    if (fd < 0) {
      printf("  [ERR] hammer t%d r%d: open create failed (%d)\n", ctx->id,
             round, fd);
      *(ctx->ok) = 0;
      continue;
    }
    for (size_t i = 0; i < sizeof(wbuf); i++)
      wbuf[i] = (uint8_t)((ctx->id * 53 + round * 17 + i) & 0xFF);

    if (fs_write_all(fd, wbuf, sizeof(wbuf)) < 0) {
      printf("  [ERR] hammer t%d r%d: write failed\n", ctx->id, round);
      *(ctx->ok) = 0;
    }
    close(fd);

    fd = open(path, O_RDONLY);
    if (fd < 0) {
      printf("  [ERR] hammer t%d r%d: reopen failed (%d)\n", ctx->id, round,
             fd);
      *(ctx->ok) = 0;
    } else {
      size_t recvd = 0;
      int r;
      while ((r = read(fd, rbuf, sizeof(rbuf))) > 0) {
        for (int i = 0; i < r; i++) {
          uint8_t exp =
              (uint8_t)((ctx->id * 53 + round * 17 + recvd + i) & 0xFF);
          if (rbuf[i] != exp) {
            printf("  [ERR] hammer t%d r%d: corruption at %d\n", ctx->id, round,
                   (int)(recvd + i));
            *(ctx->ok) = 0;
            break;
          }
        }
        recvd += (size_t)r;
      }
      if (recvd != sizeof(wbuf)) {
        printf("  [ERR] hammer t%d r%d: size %d != %d\n", ctx->id, round,
               (int)recvd, (int)sizeof(wbuf));
        *(ctx->ok) = 0;
      }
      close(fd);
    }

    if (unlink(path) < 0) {
      printf("  [ERR] hammer t%d r%d: unlink failed\n", ctx->id, round);
      *(ctx->ok) = 0;
    }
  }

  (*(ctx->done))++;
}

static int test_brutal_concurrent_hammer(void) {
  mkdir("/hm");
  volatile int done = 0;
  volatile int ok = 1;
  hammer_ctx_t workers[4];

  for (int i = 0; i < 4; i++) {
    workers[i].id = i;
    workers[i].done = &done;
    workers[i].ok = &ok;
    if (new_task(kernel_proc, fs_hammer_worker, &workers[i]) < 0) {
      printf("[FAIL] brutal_concurrent_hammer: new_task failed\n");
      return 0;
    }
  }

  while (done < 4)
    schedule();

  rmdir("/hm");
  printf("[%s] brutal_concurrent_hammer (4 tasks x 6 rounds)\n",
         ok ? "PASS" : "FAIL");
  return ok;
}

/* ---------- Brutal 4: Root & missing-parent protection ---------- */
static int test_brutal_root_and_bad_paths(void) {
  int ok = 1;

  if (unlink("/") >= 0) {
    printf("  [ERR] brutal_paths: unlink('/') succeeded!\n");
    ok = 0;
  }
  if (rmdir("/") >= 0) {
    printf("  [ERR] brutal_paths: rmdir('/') succeeded!\n");
    ok = 0;
  }
  int fd = open("/no_such_dir/file.txt", O_CREATE | O_WRONLY);
  if (fd >= 0) {
    printf("  [ERR] brutal_paths: O_CREATE inside missing dir succeeded!\n");
    close(fd);
    ok = 0;
  }

  printf("[%s] brutal_root_and_bad_paths\n", ok ? "PASS" : "FAIL");
  return ok;
}

static int test_fs_icache_leaks(void) {
  int ok = 1;
  char nm[8] = "/c/00";
  static dir_info_t ents[64];
  uint8_t buf[32];

  // 1) Create 40 files, list & stat 3 times (nothing left open)
  mkdir("/c");
  for (int i = 0; i < 40; i++) {
    nm[3] = (char)('0' + i / 10);
    nm[4] = (char)('0' + i % 10);
    unlink(nm);
    if (create(nm) < 0) {
      printf("  [ERR] ic_leaks: create %s failed\n", nm);
      ok = 0;
    }
  }

  for (int r = 0; r < 3; r++) {
    list("/c", ents, 64);
    for (int i = 0; i < 40; i++) {
      nm[3] = (char)('0' + i / 10);
      nm[4] = (char)('0' + i % 10);
      state(nm);
    }
  }

  // If refs leaked in create/list/state, opening all 40 one-at-a-time will fail
  for (int i = 0; i < 40; i++) {
    nm[3] = (char)('0' + i / 10);
    nm[4] = (char)('0' + i % 10);
    int fd = open(nm, O_RDONLY);
    if (fd < 0) {
      printf("  [ERR] ic_leaks: open %s failed (%d) - cache pinned?\n", nm, fd);
      ok = 0;
    } else {
      close(fd);
    }
  }

  // 2) 3 opens of /rf, write+close on `a`, churn 40 files, read `b` and `c2`
  unlink("/rf");
  int a = open("/rf", O_CREATE | O_RDWR);
  if (a < 0 || write(a, (const uint8_t *)"KEEP-ME", 7) != 7) {
    printf("  [ERR] ic_leaks: /rf seed failed (%d)\n", a);
    if (a >= 0)
      close(a);
    ok = 0;
  } else {
    int b = open("/rf", O_RDONLY);
    int c2 = open("/rf", O_RDONLY);
    if (write(a, (const uint8_t *)"!", 1) != 1)
      ok = 0;
    close(a);

    for (int i = 0; i < 40; i++) {
      nm[3] = (char)('0' + i / 10);
      nm[4] = (char)('0' + i % 10);
      unlink(nm);
      create(nm);
      int h = open(nm, O_WRONLY);
      if (h >= 0) {
        write(h, (const uint8_t *)"z", 1);
        close(h);
      } else {
        printf("  [ERR] ic_leaks: churn open %s failed (%d)\n", nm, h);
        ok = 0;
      }
    }

    int n1 = (b >= 0) ? read(b, buf, 20) : -1;
    if (n1 != 8 || memcmp(buf, "KEEP-ME!", 8) != 0) {
      printf("  [ERR] ic_leaks: fd b read %d bytes (expected 8 'KEEP-ME!')\n",
             n1);
      ok = 0;
    }
    int n2 = (c2 >= 0) ? read(c2, buf, 20) : -1;
    if (n2 != 8 || memcmp(buf, "KEEP-ME!", 8) != 0) {
      printf("  [ERR] ic_leaks: fd c2 read %d bytes (expected 8 'KEEP-ME!')\n",
             n2);
      ok = 0;
    }
    if (b >= 0)
      close(b);
    if (c2 >= 0)
      close(c2);
  }
  unlink("/rf");

  // 3) Unlink while open + write
  unlink("/uw");
  int u = open("/uw", O_CREATE | O_RDWR);
  if (u < 0 || write(u, (const uint8_t *)"HELLO", 5) != 5) {
    printf("  [ERR] ic_leaks: /uw seed failed (%d)\n", u);
    if (u >= 0)
      close(u);
    ok = 0;
  } else {
    if (unlink("/uw") < 0)
      ok = 0;
    int w = write(u, (const uint8_t *)"P!", 2);
    if (w != 2) {
      printf("  [ERR] ic_leaks: write to unlinked fd returned %d (exp 2)\n", w);
      ok = 0;
    }
    close(u);
  }

  for (int i = 0; i < 40; i++) {
    nm[3] = (char)('0' + i / 10);
    nm[4] = (char)('0' + i % 10);
    unlink(nm);
  }
  rmdir("/c");

  printf("[%s] fs_icache_leaks\n", ok ? "PASS" : "FAIL");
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
  passed += test_fs_ref_survives_update();
  passed += test_fs_boundaries_and_guards();
  passed += test_brutal_max_file_and_partial();
  passed += test_brutal_dir_overflow();
  passed += test_brutal_concurrent_hammer();
  passed += test_brutal_root_and_bad_paths();
  passed += test_fs_icache_leaks();
  printf("Summary: %d/16 fs test suites passed.\n", passed);
}

void test_elf() {
  int fd = open("/bin/test.elf", O_RDWR);
  if (fd < 0) {
    printf("open return error code %d", -fd);
    return;
  }
  elf_exec_t elf = elf32_load(fd);
  if (elf.cr3 == 0 && elf.entry == 0) {
    printf("error error!!");
    return;
  }

  proc_t *process = create_process_32(elf.cr3, NULL);
  if (process == NULL) {
    printf("unable to create process");
    return;
  }
  void (*entry)(void *) = (void (*)(void *))(uintptr_t)elf.entry;
  int tid = new_task(process, entry, NULL);
  wait_task(tid);
}

void test(char *args[], int argc) {
  if (argc != 1) {
    printf("USAGE: test [tasks|fs]\n");
  } else if (strcmp("tasks", args[0]) == 0) {
    test_tasks();
  } else if (strcmp("fs", args[0]) == 0) {
    test_fs();
  } else if (strcmp("elf", args[0]) == 0) {
    test_elf();
  } else {
    printf("USAGE: test [tasks|fs|elf]\n");
  }
}
