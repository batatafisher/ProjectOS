#include <stdio.h>
#include <string.h>

#define MAX_COMMAND_LENGTH 256

int main() {
  char command[MAX_COMMAND_LENGTH];
  while (1) {
    printf("Welcome to the shell!!\n");
    printf("Please start by entering a command: ");
    fgets(command, MAX_COMMAND_LENGTH, stdin);
    if (strcmp("exit", command) == 0) {
      while (1) {
        char confirm;
        printf("really leaving? :( [y/n]: ");
        confirm = getchar();
        printf("\n");
        if (confirm == 'y' || confirm == 'Y') {
          printf("bye bye!!\n");
          return 0;
        }

        else if (confirm == 'n' || confirm == 'N')
          break;

        else
          printf("can you repeat that please?\n");
      }
      continue;
    }
    printf("sorry we don\'t have the command \"%s\" yet\n", command);
  }
}
