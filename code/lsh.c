/*
 * Main source code file for lsh shell program
 *
 * You are free to add functions to this file.
 * If you want to add functions in a separate file(s)
 * you will need to modify the CMakeLists.txt to compile
 * your additional file(s).
 *
 * Add appropriate comments in your code to make it
 * easier for us while grading your assignment.
 *
 * Using assert statements in your code is a great way to catch errors early and make debugging easier.
 * Think of them as mini self-checks that ensure your program behaves as expected.
 * By setting up these guardrails, you're creating a more robust and maintainable solution.
 * So go ahead, sprinkle some asserts in your code; they're your friends in disguise!
 *
 * All the best!
 */
#include <assert.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <readline/readline.h>
#include <readline/history.h>
//------------------------------------
#include <sys/types.h>
#include <sys/wait.h>
#include <fcntl.h>    // for open() and O_* flags

// The <unistd.h> header is your gateway to the OS's process management facilities.
#include <unistd.h>

#include <signal.h>   // for signal handling

#include "parse.h"

static void print_cmd(Command *cmd);
static void print_pgm(Pgm *p);
void stripwhite(char *);

// Non-blocking reap to avoid zombies
static void reap_children_nonblocking(void) {
    while (waitpid(-1, NULL, WNOHANG) > 0) { }
}

// Minimal SIGINT handling: do not kill the shell on Ctrl-C
static volatile sig_atomic_t got_sigint = 0;
static void sigint_handler(int signo) {
    (void)signo;
    got_sigint = 1;
    // async-signal-safe: print a newline to move to a fresh prompt line
    write(STDOUT_FILENO, "\n", 1);
}

void execute_command(Command *cmd) {
  if (!cmd || !cmd->pgm) return;

  // Built-in cd
  if (cmd->pgm->pgmlist && strcmp(cmd->pgm->pgmlist[0], "cd") == 0) {
    if (!cmd->pgm->pgmlist[1]) {
      const char *home = getenv("HOME");
      if (!home) fprintf(stderr, "cd: HOME not set\n");
      else if (chdir(home) != 0) perror("cd");
    } else if (chdir(cmd->pgm->pgmlist[1]) != 0) perror("cd");
    return;
  }

  // Build array of stages in parser order (which is reversed)
  int n = 0;
  for (Pgm *t = cmd->pgm; t; t = t->next) n++;
  if (n == 0) return;

  Pgm **stages = malloc(n * sizeof(*stages));
  if (!stages) { perror("malloc"); return; }
  int k = 0;
  for (Pgm *t = cmd->pgm; t; t = t->next) stages[k++] = t;

  int in_fd = STDIN_FILENO;

  // INPUT REDIRECTION: apply to the leftmost stage
  if (cmd->rstdin) {
    int fd = open(cmd->rstdin, O_RDONLY);
    if (fd < 0) {
      perror("open rstdin");
      free(stages);
      return;
    }
    in_fd = fd;
  }

  // If background, place the whole pipeline into its own process group
  // so Ctrl-C at the prompt doesn't affect it.
  pid_t bg_pgid = 0;

  // Execute from tail to head: left-to-right in the command line
  for (int i = n - 1; i >= 0; --i) {
    int pipefd[2] = {-1, -1};
    // If there is a next stage (to the right), create a pipe for current stdout
    if (i > 0 && pipe(pipefd) < 0) {
      perror("pipe");
      break;
    }

    pid_t pid = fork();
    if (pid == 0) { // CHILD
      // Reset SIGINT to default so foreground children terminate on Ctrl-C
      signal(SIGINT, SIG_DFL);

      // Connect stdin
      if (in_fd != STDIN_FILENO) {
        if (dup2(in_fd, STDIN_FILENO) < 0) { perror("dup2 in"); _exit(1); }
      }

      // OUTPUT: either to pipe (if not the last stage) or to rstdout if specified
      if (i > 0) {
        if (dup2(pipefd[1], STDOUT_FILENO) < 0) { perror("dup2 pipe out"); _exit(1); }
      } else if (cmd->rstdout) {
        int fd = open(cmd->rstdout, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0) { perror("open rstdout"); _exit(1); }
        if (dup2(fd, STDOUT_FILENO) < 0) { perror("dup2 out"); _exit(1); }
        close(fd);
      }

      // Close fds we no longer need in the child
      if (pipefd[0] != -1) close(pipefd[0]);
      if (pipefd[1] != -1) close(pipefd[1]);
      if (in_fd != STDIN_FILENO) close(in_fd);

      execvp(stages[i]->pgmlist[0], stages[i]->pgmlist);
      perror("execvp");
      _exit(1);
    } else if (pid < 0) {
      perror("fork");
      if (pipefd[0] != -1) close(pipefd[0]);
      if (pipefd[1] != -1) close(pipefd[1]);
      break;
    }

    // PARENT: setup background process group if needed
    if (cmd->background) {
      if (bg_pgid == 0) bg_pgid = pid;
      // Place each child in the background job's process group
      if (setpgid(pid, bg_pgid) < 0) {
        // It's okay if this fails due to a race; best effort
      }
    }

    // PARENT: close ends we don't need; carry the read end forward
    if (in_fd != STDIN_FILENO) close(in_fd);
    if (pipefd[1] != -1) close(pipefd[1]);
    in_fd = pipefd[0];
  }

  if (in_fd != STDIN_FILENO) close(in_fd);

  // Foreground vs background
  if (!cmd->background) {
    // Wait for all children of this invocation.
    // Note: This can reap other children as well in a simple shell; acceptable for this assignment.
    int status;
    while (wait(&status) > 0) {}
  } else {
    // Don't wait; background job continues. Reap later to avoid zombies.
  }

  free(stages);
}


int main(void)
{
  // Install SIGINT handler so Ctrl-C doesn't kill the shell
  struct sigaction sa;
  sigemptyset(&sa.sa_mask);
  sa.sa_handler = sigint_handler;
  sa.sa_flags = SA_RESTART; // restart interrupted syscalls like readline
  if (sigaction(SIGINT, &sa, NULL) < 0) {
    perror("sigaction");
    return 1;
  }

  for (;;)
  {
    // Reap any finished background children to prevent zombies
    reap_children_nonblocking();

    char *line;
    line = readline("> ");

    if (line==NULL) {
        printf("\n");
        return 0;
    }

    if (strcmp(line, "exit") == 0) {
      free(line);
      break;
    }

    // Remove leading and trailing whitespace from the line
    stripwhite(line);

    // If stripped line not blank
    if (*line)
    {
      add_history(line);

      Command cmd;
      if (parse(line, &cmd) == 1){
        if (cmd.pgm != NULL) {
          execute_command(&cmd);
        }
      }
      else
      {
        printf("Parse ERROR\n");
      }
    }

    // Clear memory
    free(line);

    // Optional: reset flag set by Ctrl-C handler
    if (got_sigint) {
      got_sigint = 0;
    }
  }

  reap_children_nonblocking();
  return 0;
}

/*
 * Print a Command structure as returned by parse on stdout.
 *
 * Helper function, no need to change. Might be useful to study as inspiration.
 */
static void print_cmd(Command *cmd_list)
{
  printf("------------------------------\n");
  printf("Parse OK\n");
  printf("stdin:      %s\n", cmd_list->rstdin ? cmd_list->rstdin : "<none>");
  printf("stdout:     %s\n", cmd_list->rstdout ? cmd_list->rstdout : "<none>");
  printf("background: %s\n", cmd_list->background ? "true" : "false");
  printf("Pgms:\n");
  print_pgm(cmd_list->pgm);
  printf("------------------------------\n");
}

/* Print a (linked) list of Pgm:s.
 *
 * Helper function, no need to change. Might be useful to study as inpsiration.
 */
static void print_pgm(Pgm *p)
{
  if (p == NULL)
  {
    return;
  }
  else
  {
    char **pl = p->pgmlist;

    /* The list is in reversed order so print
     * it reversed to get right
     */
    print_pgm(p->next);
    printf("            * [ ");
    while (*pl)
    {
      printf("%s ", *pl++);
    }
    printf("]\n");
  }
}


/* Strip whitespace from the start and end of a string.
 *
 * Helper function, no need to change.
 */
void stripwhite(char *string)
{
  size_t i = 0;

  while (isspace(string[i]))
  {
    i++;
  }

  if (i)
  {
    memmove(string, string + i, strlen(string + i) + 1);
  }

  i = strlen(string) - 1;
  while (i > 0 && isspace(string[i]))
  {
    i--;
  }

  string[++i] = '\0';
}