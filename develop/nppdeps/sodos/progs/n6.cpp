#include <memory>
#include <stdio.h>
int main() {
  char* raw = new char[10];
  printf("a %d\n", (int)sizeof(std::unique_ptr<char[]>));
  {
    std::unique_ptr<char[]> q(raw);
    printf("b %d\n", (int)(q.get() == raw));
    q.get()[0] = 'x';
    printf("c %c\n", q.get()[0]);
    q[1] = 'z';
    printf("d %c\n", raw[1]);
    q.release();
    printf("e\n");
  }
  printf("f\n");
  { std::unique_ptr<char[]> q(raw); }
  printf("g\n");
  return 0;
}
