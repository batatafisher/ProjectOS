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

void test(char *args[], int argc) {
  if (argc == 0 || argc > 1) {
    printf("USAGE: test [tasks|...]\n");
  } else if (strcmp("tasks", args[0]) == 0)
    test_tasks();
  return;
}
