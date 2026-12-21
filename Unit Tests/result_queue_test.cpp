// Native queue test. Build with C++17 and ArduinoJson 7's src include path.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include "../ESP32/session_id.h"
#define PLAYER_STORE_HOST_TEST
using String = std::string;
static uint32_t now, renewals;
uint32_t millis() { return now; }
#define PERF_NOW() millis()
#define PERF_RECORD_SINCE(metric, start) ((void)0)
struct Console {
  void println(const char*) {}
  void printf(const char*, ...) {}
} Serial;
#ifndef __APPLE__
size_t strlcpy(char *dst, const char *src, size_t n) {
  return snprintf(dst,n,"%s",src);
}
#endif

static std::map<String,String> flashData;
struct Preferences {
  String prefix;
  bool begin(const char *ns, bool) { prefix=ns; return true; }
  void end() {}
  bool isKey(const char *k) { return flashData.count(prefix+k); }
  size_t getBytesLength(const char *k) { return flashData[prefix+k].size(); }
  size_t getBytes(const char *k, void *p, size_t n) {
    return flashData[prefix+k].copy(static_cast<char*>(p),n);
  }
  size_t putBytes(const char *k, const void *p, size_t n) {
    flashData[prefix+k].assign(static_cast<const char*>(p),n);
    return n;
  }
};
bool sessionIdRenew(char *id, size_t n) {
  ++renewals;
  return strlcpy(id,"S-ABCD1234-000001",n)<n;
}
struct Path : String {
  using String::String;
  bool isEmpty() const { return empty(); }
};
Path firebaseSessionPath(const char *id) { return sessionIdValid(id) ? id : ""; }
using Callback=void(*)(bool,const String&);
Callback done;
String sent;
bool firebaseCanSend() { return true; }
bool firebaseGet(const String&,Callback cb) { done=cb; return true; }
bool firebaseSetJson(const String&,const String &body,Callback cb) {
  sent=body;
  done=cb;
  return true;
}
#include "../ESP32/game_results.h"

int main() {
  using namespace game_results_detail;
  const char *id="P-1234567890ABCDEF1234";
  const char *directory=R"({"revision":1,"profiles":{"P-1234567890ABCDEF1234":{"name":"Nour","difficulty":2,"active":true}},"cards":{"8B4D5E4F":"P-1234567890ABCDEF1234"}})";
  players::begin(true);
  PersistedV1 old{1,2,{}};
  for (auto &r: old.queue) {
    strcpy(r.playerId,"8B4D5E4F");
    r.level=1; r.mazeSize=5; r.moves=23; r.endedAt=1700000000123ULL;
  }
  strcpy(old.queue[0].sessionId,"S-000001");
  strcpy(old.queue[0].playerName,"Different");
  strcpy(old.queue[1].sessionId,"S-000002");
  strcpy(old.queue[1].playerName,"Nour");
  flashData["resultsqueue"].assign(reinterpret_cast<const char*>(&old),sizeof(old));
  resultsLoop();
  assert(sent.empty() && resultsPendingCount()==2);
  players::received(true,directory);
  assert(players::identifyCard("8B4D5E4F")->level==2);
  assert(!players::identifyCard("FFFFFFFF"));
  assert(!players::validId("P-1234567890abcdef1234"));
  players::cache.conflict=true;
  assert(!players::legacyOwner("8B4D5E4F","Nour"));
  players::cache.conflict=false;
  now+=RESULTS_RETRY_MS;
  resultsLoop();
  assert(sent.find(id)!=String::npos && sent.find("8B4D5E4F")==String::npos);
  state()=State{};
  resultsBegin();
  auto &r=state().queue[0];
  assert(!strcmp(r.playerId,id) && !strcmp(r.sessionId,"S-000002"));
  assert(r.level==1 && r.moves==23 && r.endedAt==1700000000123ULL);
  for (auto response: {"null","  null\n","","bad JSON","{}"}) {
    resultsLoop();
    assert(state().step==Step::WRITING);
    done(false,"Permission denied");
    done(true,response);
    resultsLoop();
    assert(state().step==Step::IDLE && !renewals && resultsPendingCount()==2);
    now+=RESULTS_RETRY_MS;
  }
  resultsLoop();
  GameRecord other=r;
  ++other.moves;
  done(false,"Permission denied");
  done(true,toJson(other));
  assert(renewals==1 && !strcmp(r.sessionId,"S-ABCD1234-000001"));
  resultsLoop();
  done(false,"Permission denied");
  done(true,sent);
  assert(resultsPendingCount()==1 && !strcmp(r.playerId,"8B4D5E4F"));
  assert(!strcmp(r.sessionId,"S-000001"));
  GameRecord fresh=other;
  strcpy(fresh.sessionId,"S-000003");
  assert(resultsEnqueue(fresh));
  resultsLoop();
  done(true,sent);
  done(true,sent);
  assert(resultsSavedCount()==2 && resultsPendingCount()==1 && resultsIsPending("S-000001"));
  strcpy(fresh.sessionId,"S-000004");
  assert(resultsEnqueue(fresh));
  strcpy(fresh.sessionId,"S-000005");
  assert(resultsEnqueue(fresh));
  resultsLoop();
  done(false,"Permission denied");
  done(true,"null");
  now+=RESULTS_RETRY_MS;
  resultsLoop();
  assert(sent.find("S-000005")!=String::npos);
  done(true,sent);
  done(true,sent);
  assert(renewals==1 && resultsPendingCount()==2 && resultsIsPending("S-000004"));
  puts("Queue migration, restart, denial, conflict and read-back passed");
}
