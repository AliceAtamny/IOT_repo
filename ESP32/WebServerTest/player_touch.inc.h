// Scoped profiles, NFC enrollment and session history. The WSS service owns
// the scan lease and never returns a card UID to the form.
char profileName_[19] = "", filterId_[23] = "";
uint8_t level_ = 1, resultFilter_ = 0;
bool scanning_ = false, captured_ = false, duplicate_ = false, leaveScan_ = false;
uint32_t lastScanPoll_ = 0;

void resetProfile() {
  profileName_[0] = filterId_[0] = 0;
  resultFilter_ = 0;
  scanning_ = captured_ = duplicate_ = leaveScan_ = false;
}
JsonObjectConst profile() {
  if (selected_ < 0) return {};
  return page_["players"][selected_].as<JsonObjectConst>();
}
void selectProfile(int index) {
  selected_=index;
  JsonObjectConst p=profile();
  strlcpy(profileName_,p["name"] | "",sizeof(profileName_));
  level_=p["level"] | 1;
  go(Screen::PROFILES);
}
void drawProfile() {
  title("Players");
  JsonObjectConst p=profile();
  const bool exists=!p.isNull(), active=p["active"] | false, card=p["assigned"] | false;
  text(8,33,*profileName_ ? profileName_ : exists ? "-" : "No player selected",2);
  if (exists) {
    line(53,p["id"] | "",ui::MUTED);
    text(162,53,active ? "Active" : "Inactive",1,active ? ui::GREEN : ui::AMBER);
    if (mayEdit_) text(222,53,card ? "Card linked" : "No card");
  }
  if (scanning_) {
    line(82,captured_ ? "Card captured" : "Hold a card to the reader",ui::CYAN);
    if (duplicate_) line(105,"Already assigned. Try another card.",ui::AMBER);
    else if (!captured_) line(105,"Scan expires after 45 seconds.");
    else if (card) line(105,"Confirming will replace the previous card.",ui::AMBER);
    tile(4,"Cancel",B_HOME);
    tile(5,"Confirm",B_SAVE,ui::GREEN,captured_);
    drawButtons();
    return;
  }
  pager(selected_,page_["players"].size());
  if (admin_) addBtn({162,78,154,33},"New player",B_NEW,ui::GREEN,1);
  if (exists) {
    char level[32]; snprintf(level,sizeof(level),"Difficulty %u",level_);
    line(65,level,ui::MUTED);
    tile(5,"Results",B_PROFILE_HISTORY,ui::VIOLET,mayViewGames_);
    if (mayEdit_) {
      addBtn({4,116,101,37},"Name",B_NAME);
      addBtn({110,116,101,37},"Level",B_LEVEL);
      addBtn({216,116,100,37},card ? "Replace" : "Assign",B_CARD);
      addBtn({4,157,101,37},active ? "Deactivate" : "Activate",B_ACTIVE,ui::AMBER,1);
      addBtn({110,157,101,37},"Revoke",B_REVOKE,ui::CORAL,1,card);
      if (admin_) addBtn({216,157,100,37},"Delete",B_DELETE,ui::CORAL,1);
      tile(4,"Save",B_SAVE,ui::GREEN);
    }
  } else if (admin_) {
    line(143,"Tap New player to enter a name and scan a card.");
  }
  drawButtons();
}
void startScan() {
  JsonDocument body;
  body["op"]="scan";
  body["id"]=profile()["id"] | "";
  submit(body,Reply::SCAN);
}
void pollCard() {
  if (scanning_ && !captured_ && awaiting_==Reply::NONE && millis()-lastScanPoll_>=900) {
    lastScanPoll_=millis();
    request("scanStatus",Reply::SCAN_STATUS);
  }
}
void scanResponse(Reply reply, JsonDocument &d) {
  if (leaveScan_) { home(); return; }
  bool got=d["captured"] | false, duplicate=d["duplicate"] | false;
  if (reply==Reply::SCAN_STATUS && got==captured_ && duplicate==duplicate_) return;
  scanning_=true;
  captured_=got;
  duplicate_=duplicate;
  go(Screen::PROFILES);
}
void profileButton(uint8_t id) {
  if (id==B_PREV || id==B_NEXT) {
    selectProfile(selected_<0 && id==B_PREV ? int(page_["players"].size())-1 : selected_+(id==B_NEXT ? 1 : -1));
    return;
  }
  if (id==B_PROFILE_HISTORY && mayViewGames_) {
    strlcpy(filterId_,profile()["id"] | "",sizeof(filterId_));
    history();
    return;
  }
  if (!mayEdit_) return;
  switch (id) {
    case B_NEW:
      if (!admin_) break;
      selected_=-1; profileName_[0]=0; level_=1;
      editField(B_NAME,"New player name (1-18)","",18);
      break;
    case B_NAME: editField(id,"Player name (1-18)",profileName_,18); break;
    case B_LEVEL: level_=level_%3+1; go(Screen::PROFILES); break;
    case B_CARD: startScan(); break;
    case B_SAVE:
      // The captured-card preview already shows the target and replacement warning.
      if (scanning_ && captured_) { action_=id; saveProfile(); }
      else confirm(id,"Save changes?",profileName_,profile()["id"] | "");
      break;
    case B_DELETE:
      if (admin_) confirm(id,"Delete profile?",profile()["name"] | "","Unlink accounts first. History is kept.");
      break;
    case B_ACTIVE: confirm(id,(profile()["active"] | false) ? "Deactivate profile?" : "Activate profile?",
                           profile()["name"] | "",profile()["id"] | ""); break;
    case B_REVOKE: confirm(id,"Revoke this card?",profile()["name"] | "",profile()["id"] | ""); break;
    default: break;
  }
}
void saveProfile() {
  if (!mayEdit_) return;
  JsonObjectConst p=profile();
  JsonDocument body;
  body["id"]=p["id"] | "";
  body["version"]=page_["version"];
  body["confirm"]=true;
  switch (action_) {
    case B_SAVE:
      body["op"]=p ? "save" : "create";
      body["name"]=(const char *)profileName_;
      body["level"]=level_;
      if (captured_) body["useScan"]=true;
      break;
    case B_ACTIVE: body["op"]=(p["active"] | false) ? "disable" : "enable"; break;
    case B_REVOKE: body["op"]="revoke"; break;
    case B_DELETE: if (!admin_) return; body["op"]="delete"; break;
    default: return;
  }
  submit(body,Reply::SAVED);
}

const char *filterLabel() const {
  return resultFilter_==0 ? "All results" : resultFilter_==1 ? "SUCCESS" : "TIMEOUT";
}
void history(bool more=false) {
  JsonDocument body;
  body["op"]="history";
  if (*filterId_) body["playerId"]=(const char *)filterId_;
  if (resultFilter_) body["result"]=filterLabel();
  if (more) body["cursor"]=page_["cursor"];
  submit(body,Reply::HISTORY);
}
void utc(uint64_t ms) {
  if (!ms) return;
  time_t when=ms/1000;
  struct tm t;
  char stamp[32];
  if (gmtime_r(&when,&t) && strftime(stamp,sizeof(stamp),"%Y-%m-%d %H:%M UTC",&t))
    line(143,stamp,ui::MUTED);
}
void drawHistory() {
  title("History");
  pager(selected_,page_["sessions"].size());
  addBtn({162,78,154,33},filterLabel(),B_FILTER,ui::AMBER,1);
  JsonObjectConst s=page_["sessions"][selected_].as<JsonObjectConst>();
  if (s) {
    char lineText[80];
    const char *sid=s["sessionId"] | "";                 // long IDs: show the end (install tail + counter)
    if (strlen(sid)>12) sid+=strlen(sid)-12;
    snprintf(lineText,sizeof(lineText),"%.18s  /  %.12s  /  %.8s",s["playerName"] | "",sid,s["result"] | "");
    line(38,lineText,ui::GREEN);
    line(55,s["playerId"] | "",ui::MUTED);
    snprintf(lineText,sizeof(lineText),"Level %u  %u s  %u moves  %u hits  %u pauses",s["level"] | 1u,
             s["durationSec"] | 0u,s["moves"] | 0u,s["wallHits"] | 0u,s["pauses"] | 0u);
    line(123,lineText);
    utc(s["endedAt"] | uint64_t(0));
    if (admin_) tile(5,"Delete",B_DELETE,ui::CORAL);
  } else line(46,"No matching games on this page.",ui::MUTED);
  tile(2,"First page",B_REFRESH);
  tile(3,"More",B_MORE,ui::CYAN,!page_["cursor"].isNull());
  if (*filterId_) line(214,filterId_,ui::AMBER);
  drawButtons();
}
void drawAudit() {
  title("Audit log");
  pager(selected_,page_["entries"].size());
  JsonObjectConst entry=page_["entries"][selected_].as<JsonObjectConst>();
  if (entry) {
    line(35,entry["op"] | "",ui::GREEN);
    line(53,entry["uid"] | "",ui::MUTED);
    line(121,entry["target"] | "");
    utc(entry["at"] | uint64_t(0));
  } else line(35,"No events available.");
  tile(5,"Refresh",B_REFRESH);
  drawButtons();
}
void historyButton(uint8_t id) {
  bool audit=screen_==Screen::EVENTS;
  switch (id) {
    case B_PREV: case B_NEXT:
      selected_+=id==B_NEXT ? 1 : -1; go(screen_); break;
    case B_REFRESH: if (audit) request("audit",Reply::AUDIT); else history(); break;
    case B_FILTER: resultFilter_=(resultFilter_+1)%3; history(); break;
    case B_MORE: history(true); break;
    case B_DELETE:
      if (admin_ && !audit) confirm(id,"Delete game history?",page_["sessions"][selected_]["sessionId"] | "",
                                   "This permanently removes this result.");
      break;
    default: break;
  }
}
void deleteSession() {
  JsonDocument body;
  body["op"]="historyDelete";
  body["sessionId"]=page_["sessions"][selected_]["sessionId"];
  body["confirm"]=true;
  submit(body,Reply::SAVED);
}
