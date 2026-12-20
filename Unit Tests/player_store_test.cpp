// Native test with the same ArduinoJson headers as the firmware.
#include <ArduinoJson.h>
#include <cassert>
#include <string>
#include <cstdio>
#define PLAYER_STORE_HOST_TEST
using String=std::string;
#ifndef __APPLE__
size_t strlcpy(char *dst,const char *src,size_t n) {
  snprintf(dst,n,"%s",src);
  return strlen(src);
}
#endif
uint32_t millis() { return 50000; }
uint32_t esp_random() { return 32; }
struct Preferences {
  std::string saved;
  bool begin(const char*,bool) { return true; }
  bool isKey(const char*) { return !saved.empty(); }
  size_t getBytesLength(const char*) { return saved.size(); }
  size_t getBytes(const char*,void *p,size_t n) { memcpy(p,saved.data(),n); return n; }
  size_t putBytes(const char*,const void *p,size_t n) { saved.assign((const char*)p,n); return n; }
};
using Done=void(*)(bool,const String&);
String cloud="null";
bool firebaseConnected() { return true; }
bool firebaseCanSend() { return true; }
bool firebaseGet(const char*,Done cb) { cb(true,cloud); return true; }
bool firebaseSetJson(const char*,const String &s,Done) { cloud=s; return true; }
#include "../ESP32/player_admin.h"

int main() {
  using namespace players;
  const char *a="P-1234567890ABCDEF1234", *b="P-1234567890ABCDEF5678";
  begin(true);
  Directory d{};
  assert(!validName("   ") && !validName("<script>") && !validName("1234567890123456789"));
  assert(!validCard("ABCD") && !validCard("FFFFFFFFZ"));
  assert(!edit(d,"create","","Ana",1,"11223344",a));
  Directory tmp=d;
  assert(edit(tmp,"create","","Bob",1,"11223344",b));
  tmp=d;
  assert(edit(tmp,"create","","Bob",1,"",b));
  assert(!edit(d,"create","","Bob",2,"11112222333344",b));
  assert(!edit(d,"disable",a,"",0,"",""));
  assert(!d.identify("11223344"));
  tmp=d;
  assert(edit(tmp,"save",b,"Bob",1,"11223344",""));
  assert(!edit(d,"enable",a,"",0,"",""));
  assert(!edit(d,"save",a,"Ana O'Neil",3,"ABCDEF00",""));
  assert(!d.identify("11223344") && !strcmp(d.identify("ABCDEF00")->id,a));
  assert(commit({d,true,false}));
  players::sync(); assert(writing);
  nextSync=0; players::sync(); assert(uploading);
  sent(false,"timeout"); nextSync=0; players::sync();
  assert(!cache.dirty && cache.dir.revision==1 && same(cache.dir,d));
  d=cache.dir;
  assert(!edit(d,"revoke",a,"",0,"",""));
  assert(commit({d,true,false}));
  cache={}; begin(true);
  assert(cache.dirty && !cache.dir.identify("ABCDEF00"));
  assert(decode(cloud,tmp));
  assert(!edit(tmp,"save",b,"Robert",2,"",""));
  received(true,encode(tmp));
  assert(cache.conflict && !cache.dir.identify("ABCDEF00"));
  cache={}; begin(true); assert(cache.conflict);
  assert(!edit(d,"delete",a,"",0,"",""));
  assert(d.count==1 && d.find(a)<0 && d.find(b)==0);
  assert(!decode("{\"revision\":2,\"cards\":{\"ABCDEF00\":\"absent\"}}",tmp));
  assert(!decode("{\"revision\":2,\"profiles\":true}",tmp));
  assert(!decode("bad JSON",tmp));
  assert(strstr(summary(),"Conflict"));
  Request r{};
  idle=true;
  r.version=generation;
  strcpy(r.op,"local");
  assert(!apply(r) && !cache.conflict && cache.dirty);
  assert(apply(r)); // stale version
  r.version=generation;
  r.token=77;
  strcpy(r.op,"scan");
  assert(!apply(r));
  assert(capture("11112222333344") && scan.duplicate && !*scan.card);
  assert(capture("01234567") && *scan.card);
  strcpy(r.op,"create"); strcpy(r.name,"New"); r.level=1;
  assert(!apply(r) && cache.dir.identify("01234567") && !scan.token);
  assert(!cache.dir.identify("ABCDEF00"));
  puts("Player model, NVS restart, cloud round trip and conflict tests passed");
}
