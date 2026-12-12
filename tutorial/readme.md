# cframework in ten steps

A short tutorial for C programmers. Each step is one small program that adds one idea to the steps before it. Read
its `main.c` from the top: the comment there is the lesson, and the code is short enough to read whole.

## Running a step

You need brick, cframework's build tool. Build it once, as the [readme](../readme.md) at the repository root shows,
and put it on your PATH. Then, in a step's folder:

```
cd 01-hello
brick build
output/linux-amd64-debug/01-hello
```

The output folder is named for the machine: `output/windows-amd64-debug/01-hello.exe` on Windows, for example. A
step's folder holds only its `main.c` and a one-line `brick.project`, and brick finds cframework in the folders above.
To start a program of your own, copy a step's folder.

## The steps

| Step | What it shows | What it replaces in C |
|---|---|---|
| [01-hello](01-hello/main.c) | `Main`, which cframework calls; writing to standard output | `int main(void)`, `puts` |
| [02-printing](02-printing/main.c) | `{}` in the text, and each value wrapped by a function that names its type | `printf("%d")` |
| [03-strings](03-strings/main.c) | strings that know their length, parts without copies, the command line | `strlen`, `strncpy`, `argv` |
| [04-errors](04-errors/main.c) | one way to fail: an error value, compared with `==` | `-1` and `errno` |
| [05-memory](05-memory/main.c) | allocators, `NewValue` and `DeleteValue`, the memory check | `malloc`, `free`, valgrind |
| [06-cleanup](06-cleanup/main.c) | `Deferred`: cleanup at every return | `goto cleanup` |
| [07-arrays](07-arrays/main.c) | arrays that know their length; `len`, `at`, `part` and `append`, as in Go; lists that grow | a count beside every array |
| [08-files](08-files/main.c) | a whole file in one call, `errors.NotFound` | `fopen`, `fgets`, `fclose` |
| [09-options](09-options/main.c) | a table of options: parsing, ranges, `--help` | `getopt` |
| [10-threads](10-threads/main.c) | threads that return errors, and channels | pthreads and mutexes |

## After the tutorial

[../samples/](../samples/) has one program per feature, including what the tutorial leaves out: sockets, DNS, event
loops, tasks, processes, logs, hashes, random numbers and time. [design.md](../design.md) gives the reasons
behind each choice.
