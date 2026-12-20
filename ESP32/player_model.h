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
    if (p.id[22] || p.name[18] || p.card[14] || strlen(p.id)!=22 ||
        strncmp(p.id,"P-",2) || !hex(p.id+2) || !validName(p.name) ||
        p.level<1 || p.level>3 || p.active>1 || d.find(p.id)!=i ||
        (*p.card && (!validCard(p.card) || d.owner(p.card)!=i))) return false;
  }
  return true;
}
// Mutate a candidate only. Publish it after a successful NVS commit.
inline const char *edit(Directory &d,const char *op,const char *id,const char *name,
                        int level,const char *scan,const char *newId) {
  int i=d.find(id);
  if (!strcmp(op,"create")) {
    if (*id || d.count==capacity) return "Directory full or invalid selection";
    if (!validCard(scan)) return "Scan a card first";
    i=d.count++;
    d.rows[i]={};
    strcpy(d.rows[i].id,newId);
    d.rows[i].active=1;
  } else if (i<0) return "Player missing. Refresh";
  Profile &p=d.rows[i];
  if (!strcmp(op,"create") || !strcmp(op,"save")) {
    if (!validName(name)) return "Use 1-18 letters, digits, space or ._'-";
    if (level<1 || level>3) return "Choose difficulty 1 to 3";
    strcpy(p.name,name);
    p.level=level;
    if (*scan) {
      int other=d.owner(scan);
      if (!validCard(scan) || (other>=0 && other!=i)) return "Card already assigned";
      strcpy(p.card,scan);
    }
  } else if (!strcmp(op,"revoke")) p.card[0]=0;
  else if (!strcmp(op,"disable")) p.active=0;
  else if (!strcmp(op,"enable")) p.active=1;
  else if (!strcmp(op,"delete")) {
    d.rows[i]=d.rows[--d.count];
    d.rows[d.count]={};
  } else return "Unknown operation";
  return valid(d) ? nullptr : "Invalid profile or duplicate ID";
}
}
