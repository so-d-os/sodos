#include <map>
#include <vector>
#include <memory>
#include <stdio.h>
struct Img { int w; Img(int x) : w(x) {} };
struct Fwd;
struct Dono { std::unique_ptr<Fwd> p; Dono(); ~Dono(); int v() const; };
struct Fwd { int k; };
Dono::Dono() : p(new Fwd()) { p->k = 6; }
Dono::~Dono() = default;
int Dono::v() const { return p->k; }
int main() {
  std::map<int, std::unique_ptr<Img>> m;
  m[1] = std::make_unique<Img>(7);
  std::vector<std::unique_ptr<Img>> v;
  v.push_back(std::make_unique<Img>(3));
  v.push_back(std::make_unique<Img>(4));
  std::shared_ptr<Img> s = std::make_shared<Img>(9);
  std::shared_ptr<Img> s2 = s;
  Dono d;
  printf("%d %d %d %d %d %d\n", m[1]->w, (int)v.size(), v[1]->w, s2->w, (int)s.use_count(), d.v());
  return 0;
}
