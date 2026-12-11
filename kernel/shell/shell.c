#include "commands/commands.h"
#include "fs/pipe.h"
#include "kernel/elf.h"
#include "task/process.h"
#include "task/scheduler.h"
#include "task/task.h"
#include <fs/vfs.h>
#include <input/keyboard.h>
#include <kernel/asmutils.h>
#include <kernel/panic.h>
#include <kernel/shell.h>
#include <kernel/tty.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define INIT_BUFFER_SIZE 128
#define BUFFER_ADDITION_COUNT 16

static char *buffer;
static size_t buffer_len;
static size_t buffer_size;

static char current_directory[CD_PATH_MAX] = "/";

volatile int shell_command_ready = 0;

// The array of all your shell commands
shell_command_t command_registry[] = {
    {.name = "echo",
     .description = "Prints text back to the terminal",
     .command = echo},
    //{.name = "badapple",
    //.description =
    //    "plays bad apple frames in ascii format directly in the terminal",
    //.command = badapple},
    {.name = "clear",
     .description = "clears the terminal screen",
     .command = clear},
    {.name = "ls",
     .description = "prints the working directores entries to the terminal",
     .command = ls},
    {.name = "cd",
     .description = "changing the working directory",
     .command = cd},
    {.name = "touch", .description = "create a new file", .command = touch},
    {.name = "pwd",
     .description = "get current working directory",
     .command = pwd},
    {.name = "mkdir",
     .description = "creates new directories",
     .command = mk_dir},
    {.name = "rm", .description = "remove files of directories", .command = rm},
    {.name = "cat", .description = "read file contents", .command = cat},
    {.name = "put", .description = "write to a file", .command = put},
    {.name = "heap",
     .description = "somthing related to the heap",
     .command = heap},
    {.name = "test", .description = "running various tests", .command = test}};

int num_commands = sizeof(command_registry) / sizeof(shell_command_t);

const char *shell_get_cwd(void) { return current_directory; }

void normalize_path(char *path) {
  const char *in = path;
  char *out = path;
  *out++ = '/';

  while (*in) {
    while (*in == '/')
      in++;
    const char *start = in;
    while (*in && *in != '/')
      in++;
    size_t len = (size_t)(in - start);
    if (len == 0)
      break;

    if (len == 1 && start[0] == '.')
      continue;

    if (len == 2 && start[0] == '.' && start[1] == '.') {
      while (out > path + 1 && out[-1] != '/')
        out--;
      if (out > path + 1)
        out--;
      continue;
    }

    if (out > path + 1)
      *out++ = '/';
    memmove(out, start, len);
    out += len;
  }
  *out = '\0';
}

int shell_set_cwd(char *path) {
  size_t len = strlen(path);

  if (len + 1 >= CD_PATH_MAX)
    return -1;

  memcpy(current_directory, path, len + 1);
  normalize_path(current_directory);
  return 0;
}

void clear_shell_buffer() {
  kfree(buffer);
  buffer = kmalloc(sizeof(char) * INIT_BUFFER_SIZE);
  if (buffer == NULL) {
    abort();
  }
  buffer_size = INIT_BUFFER_SIZE;
  buffer[0] = '\0';
  buffer_len = 0;
}

char *get_full_path(char *path) {
  if (path[0] == '/') {
    if (strlen(path) >= CD_PATH_MAX)
      return "err";
    return path;
  } else {
    if (strlen(path) + strlen(shell_get_cwd()) + 2 >= CD_PATH_MAX)
      return "err";
    static char full_path[CD_PATH_MAX] = "";
    strcpy(full_path, shell_get_cwd());
    size_t len = strlen(full_path);
    if (len > 0 && full_path[len - 1] != '/')
      strcat(full_path, "/");
    strcat(full_path, path);
    return full_path;
  }
}

void init_shell() {
  buffer = NULL;
  clear_shell_buffer();
}

int split_shell_command(char *str, char *args[], int max_args) {
  int argc = 0;
  char *p = str;

  while (*p != '\0' && argc < max_args) {
    while (*p == ' ')
      p++;

    if (*p == '\0')
      break;

    args[argc++] = p;

    while (*p != '\0' && *p != ' ')
      p++;

    if (*p == ' ') {
      *p = '\0';
      p++;
    }
  }
  return argc;
}

void shell_builtins(char *argv[], int argc) {
  if (argc == 0)
    printf("ERROR: no command was provided\n");
  else {
    int i = 0;
    while (strcmp(argv[0], command_registry[i].name) != 0) {
      i++;
      if (i >= num_commands) {

        printf("%s : command not found\n", argv[0]);
        clear_shell_buffer();
        return;
      }
    }
    command_registry[i].command(argv + 1, argc - 1);
  }
  clear_shell_buffer();
  return;
}

void shell(char *command) {
  char *argv[16];
  int argc = split_shell_command(command, argv, 16);
  if (argc == 0)
    printf("ERROR: no command was provided\n");
  else {
    if (strchr(argv[0], '/') != NULL) {
      char *path = (char *)kmalloc(CD_PATH_MAX);
      if (path == NULL) {
        printf("unexpected error");
        return;
      }
      memcpy(path, argv[0], strlen(argv[0]) + 1);
      path = get_full_path(path);
      int fd = open(path, O_RDONLY);
      if (fd < 0) {
        printf("Failed to open file!\n");
        close(fd);
        return;
      }
      elf_exec_t elf = elf32_load(fd);
      if (elf.cr3 == 0 && elf.entry == 0) {
        printf("failed to excute file\n");
        close(fd);
        return;
      }
      proc_t *process = create_process_32(
          elf.cr3, NULL); // TODO: might be replaced by fork/exec later
      if (!process) {
        printf("failed to create process!\n");
        close(fd);
        return;
      }
      void (*entry)(void *) = (void (*)(void *))(uintptr_t)elf.entry;
      int tid = new_task(process, entry, NULL);
      wait_task(tid);
      close(fd);
      clear_shell_buffer();
      return;
    } else
      shell_builtins(argv, argc); // NOTE: used now until i port the rest of the
                                  // commands as excutables
  }
}

int once = 1;
void run_shell() {
  printf("ProjectOS> ");
  size_t len = 0;
  while (fgets(buffer + len, buffer_size - len, STDIN) != NULL) {
    len += strlen(buffer + len);
    if (len > 0 && buffer[len - 1] == '\n') {
      buffer[len - 1] = '\0'; // strip '\n' for split_shell_command()
      break;
    }
    buffer_size += INIT_BUFFER_SIZE;
    buffer = krealloc(buffer, buffer_size);
    if (!buffer)
      abort();
  }
  if (buffer)
    shell(buffer);
  else
    printf("error while handling input");
}
