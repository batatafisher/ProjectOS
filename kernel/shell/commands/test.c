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

static int test_fs_flags_and_trunc(void) {
  const char *p = "/t_flags.txt";
  uint8_t buf[32];
  int ok = 1;
  unlink(p);

  int fd = open(p, O_CREATE | O_RDWR);
  if (fd < 0 || write(fd, (const uint8_t *)"hello world", 11) != 11)
    ok = 0;
  if (fd >= 0)
    close(fd);

  if ((fd = open(p, O_RDONLY)) < 0 || write(fd, (const uint8_t *)"x", 1) >= 0)
    ok = 0;
  if (fd >= 0)
    close(fd);

  if ((fd = open(p, O_WRONLY)) < 0 || write(fd, (const uint8_t *)"HI", 2) != 2)
    ok = 0;
  if (fd >= 0)
    close(fd);

  if ((fd = open(p, O_RDONLY)) < 0 || read(fd, buf, 11) != 11 ||
      memcmp(buf, "HIllo world", 11) != 0)
    ok = 0;
  if (fd >= 0)
    close(fd);

  if ((fd = open(p, O_WRONLY | O_TRUNC)) < 0 ||
      write(fd, (const uint8_t *)"ok", 2) != 2)
    ok = 0;
  if (fd >= 0)
    close(fd);

  if ((fd = open(p, O_RDONLY)) < 0 || read(fd, buf, 8) != 2 ||
      memcmp(buf, "ok", 2) != 0)
    ok = 0;
  if (fd >= 0)
    close(fd);

  unlink(p);
  printf("[%s] fs_flags_and_trunc\n", ok ? "PASS" : "FAIL");
  return ok;
}

static int test_fs_indirect_and_sparse(void) {
  const char *p = "/t_ind.bin";
  uint8_t wbuf[512], rbuf[512];
  int ok = 1;
  unlink(p);

  // Write 20 KiB across direct (12 KiB) -> single-indirect boundary
  int fd = open(p, O_CREATE | O_WRONLY | O_TRUNC);
  if (fd < 0) {
    printf("[FAIL] fs_indirect_and_sparse: open failed\n");
    return 0;
  }
  for (size_t off = 0; off < 20480; off += sizeof(wbuf)) {
    for (size_t i = 0; i < sizeof(wbuf); i++)
      wbuf[i] = (uint8_t)(((off + i) * 7 + 3) & 0xFF);
    if (write(fd, wbuf, sizeof(wbuf)) != sizeof(wbuf))
      ok = 0;
  }
  // Writing past max single-indirect size (268 * 1024 = 274432) must fail
  if (seek(fd, 274432) < 0 || write(fd, wbuf, 1) >= 0)
    ok = 0;
  close(fd);

  // Verify 20 KiB contents
  fd = open(p, O_RDONLY);
  for (size_t off = 0; ok && off < 20480; off += sizeof(rbuf)) {
    if (read(fd, rbuf, sizeof(rbuf)) != sizeof(rbuf)) {
      ok = 0;
      break;
    }
    for (size_t i = 0; i < sizeof(rbuf); i++) {
      if (rbuf[i] != (uint8_t)(((off + i) * 7 + 3) & 0xFF)) {
        ok = 0;
        break;
      }
    }
  }
  if (fd >= 0)
    close(fd);

  // Shrink from 20 KiB -> 5000B (frees i_block[12] + zeroes tail), then test
  // sparse hole
  if (truncate(p, 5000) < 0)
    ok = 0;
  fd = open(p, O_RDWR);
  if (fd < 0 || seek(fd, 15000) < 0 ||
      write(fd, (const uint8_t *)"END", 3) != 3)
    ok = 0;
  if (fd >= 0 &&
      (seek(fd, 14000) < 0 || read(fd, rbuf, 16) != 16 || rbuf[0] != 0))
    ok = 0;
  if (fd >= 0)
    close(fd);

  unlink(p);
  printf("[%s] fs_indirect_and_sparse\n", ok ? "PASS" : "FAIL");
  return ok;
}

static int test_fs_icache_and_unlink(void) {
  const char *p = "/t_unl.txt";
  char nm[8] = "/c/00";
  uint8_t buf[16];
  int ok = 1;
  unlink(p);

  int fd = open(p, O_CREATE | O_WRONLY | O_TRUNC);
  if (fd < 0 || write(fd, (const uint8_t *)"HELLO", 5) != 5)
    ok = 0;
  if (fd >= 0)
    close(fd);

  int fd1 = open(p, O_RDWR);
  int fd2 = open(p, O_RDONLY);
  if (fd1 < 0 || fd2 < 0 || unlink(p) < 0)
    ok = 0;

  // Recreate same path while old unlinked inode stays open
  int fnew = open(p, O_CREATE | O_WRONLY | O_TRUNC);
  if (fnew < 0 || write(fnew, (const uint8_t *)"NEW", 3) != 3)
    ok = 0;
  if (fnew >= 0)
    close(fnew);

  // Churn 35 files to force icache eviction around pinned fd1/fd2
  mkdir("/c");
  for (int i = 0; i < 35; i++) {
    nm[3] = (char)('0' + i / 10);
    nm[4] = (char)('0' + i % 10);
    int h = open(nm, O_CREATE | O_WRONLY | O_TRUNC);
    if (h >= 0)
      close(h);
    else
      ok = 0;
  }

  if (fd1 >= 0 && write(fd1, (const uint8_t *)"P!", 2) != 2)
    ok = 0;
  if (fd1 >= 0)
    close(fd1);
  if (fd2 < 0 || read(fd2, buf, 16) != 5 || memcmp(buf, "P!LLO", 5) != 0)
    ok = 0;
  if (fd2 >= 0)
    close(fd2);

  if ((fnew = open(p, O_RDONLY)) < 0 || read(fnew, buf, 16) != 3 ||
      memcmp(buf, "NEW", 3) != 0)
    ok = 0;
  if (fnew >= 0)
    close(fnew);

  for (int i = 0; i < 35; i++) {
    nm[3] = (char)('0' + i / 10);
    nm[4] = (char)('0' + i % 10);
    unlink(nm);
  }
  rmdir("/c");
  unlink(p);
  printf("[%s] fs_icache_and_unlink\n", ok ? "PASS" : "FAIL");
  return ok;
}

typedef struct {
  int id;
  volatile int *done;
  volatile int *ok;
} fs_worker_ctx_t;

static void fs_worker(void *arg) {
  fs_worker_ctx_t *ctx = (fs_worker_ctx_t *)arg;
  char path[16] = "/hm/t0_0";
  uint8_t wbuf[1500], rbuf[512];
  path[5] = (char)('0' + ctx->id);

  for (int r = 0; r < 4; r++) {
    path[7] = (char)('0' + r);
    for (size_t i = 0; i < sizeof(wbuf); i++)
      wbuf[i] = (uint8_t)((ctx->id * 31 + r * 17 + i) & 0xFF);

    int fd = open(path, O_CREATE | O_WRONLY | O_TRUNC);
    if (fd < 0 || write(fd, wbuf, sizeof(wbuf)) != sizeof(wbuf))
      *(ctx->ok) = 0;
    if (fd >= 0)
      close(fd);

    fd = open(path, O_RDONLY);
    size_t recvd = 0;
    int n;
    while (fd >= 0 && (n = read(fd, rbuf, sizeof(rbuf))) > 0) {
      for (int i = 0; i < n; i++) {
        if (rbuf[i] != (uint8_t)((ctx->id * 31 + r * 17 + recvd + i) & 0xFF))
          *(ctx->ok) = 0;
      }
      recvd += (size_t)n;
    }
    if (recvd != sizeof(wbuf))
      *(ctx->ok) = 0;
    if (fd >= 0)
      close(fd);
    unlink(path);
  }
  (*(ctx->done))++;
}

static int test_fs_concurrent(void) {
  mkdir("/hm");
  volatile int done = 0, ok = 1;
  fs_worker_ctx_t w[4];
  for (int i = 0; i < 4; i++) {
    w[i] = (fs_worker_ctx_t){.id = i, .done = &done, .ok = &ok};
    if (new_task(kernel_proc, fs_worker, &w[i]) < 0)
      ok = 0;
  }
  while (ok && done < 4)
    schedule();
  rmdir("/hm");
  printf("[%s] fs_concurrent (4 tasks)\n", ok ? "PASS" : "FAIL");
  return ok;
}

static int test_fs_guards(void) {
  int ok = 1;
  uint8_t b[4];
  mkdir("/gd");
  int fd = open("/gd/f", O_CREATE | O_WRONLY);
  if (fd >= 0)
    close(fd);

  if (unlink("/") >= 0 || rmdir("/") >= 0 || rmdir("/gd") >= 0 ||
      unlink("/gd") >= 0 || open("/nope/f", O_CREATE | O_WRONLY) >= 0)
    ok = 0;

  if ((fd = open("/gd", O_RDONLY)) >= 0) {
    if (read(fd, b, sizeof(b)) >= 0)
      ok = 0;
    close(fd);
  }

  unlink("/gd/f");
  if (rmdir("/gd") < 0)
    ok = 0;
  printf("[%s] fs_guards\n", ok ? "PASS" : "FAIL");
  return ok;
}

void test_fs(void) {
  int passed = 0;
  passed += test_fs_flags_and_trunc();
  passed += test_fs_indirect_and_sparse();
  passed += test_fs_icache_and_unlink();
  passed += test_fs_concurrent();
  passed += test_fs_guards();
  printf("Summary: %d/5 fs test suites passed.\n", passed);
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
