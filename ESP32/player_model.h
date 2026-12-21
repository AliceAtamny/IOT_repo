#pragma once
#include <stdint.h>
#include <string.h>

namespace players {
constexpr unsigned capacity = 16;
struct Profile {
  char id[23], name[19], card[15];
  uint8_t level, active;
};
struct Directory {
  uint32_t revision;
  Profile rows[capacity];
  uint8_t count;
  int find(const char *id) const {
    for (int i=0; i<count; ++i) if (!strcmp(rows[i].id,id)) return i;
    return -1;
  }
  int owner(const char *card) const {
    if (*card) for (int i=0; i<count; ++i) if (!strcmp(rows[i].card,card)) return i;
    return -1;
  }
  const Profile *identify(const char *card) const {
    int i=owner(card);
    return i>=0 && rows[i].active ? rows+i : nullptr;
  }
};
inline bool hex(const char *s) { return strspn(s,"0123456789ABCDEF")==strlen(s); }
inline bool validId(const char *s) {
  return strlen(s)==22 && !strncmp(s,"P-",2) && hex(s+2);
}
inline bool validCard(const char *s) { return (strlen(s)==8 || strlen(s)==14) && hex(s); }
inline bool validName(const char *s) {
  size_t n=strlen(s);
  return n && n<=18 && *s!=' ' && s[n-1]!=' ' &&
    strspn(s,"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 ._'-")==n &&
    strspn(s," ._'-")!=n;
}
inline bool valid(const Directory &d) {
  if (d.count>capacity) return false;
  for (int i=0;i<d.count;i++) {
    const Profile &p=d.rows[i];
    if (p.id[22] || p.name[18] || p.card[14] || !validId(p.id) || !validName(p.name) ||
        p.level<1 || p.level>3 || p.active>1 || d.find(p.id)!=i ||
        (*p.card && (!validCard(p.card) || d.owner(p.card)!=i))) return false;
  }
  return true;
}
}
