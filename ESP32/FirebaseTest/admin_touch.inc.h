// Included inside WifiSettingsUi. A single in-flight request belongs to this
// console session. Never read the device's offline cache to build admin screens.
enum class Reply : uint8_t {
  NONE, LOGIN, ACCOUNTS, LINKS, DIRECTORY, SCAN, SCAN_STATUS, CANCEL_SCAN,
  HISTORY, AUDIT, SETTINGS, SAVED, CREATED, NETWORKS, NETWORK, CONNECT, HOTSPOT, PLAYER
};
Reply awaiting_ = Reply::NONE;
uint32_t requestedAt_ = 0;
bool signedIn_ = false, admin_ = false, mayEdit_ = false, mayViewGames_ = false;
char email_[255] = "";
JsonDocument page_;
Screen origin_ = Screen::HOME;
uint8_t action_ = B_NONE;
int selected_ = 0;

// Shared controls fit the existing 320 by 240 landscape layout.
void tile(int i, const char *label, uint8_t id, uint16_t color = ui::CYAN, bool enabled = true) {
  addBtn({int16_t(4 + 158 * (i % 2)), int16_t(116 + 41 * (i / 2)), 154, 37},
         label, id, color, strlen(label) > 12 ? 1 : 2, enabled);
}
void title(const char *label) {
  header(label);
  addBtn({230, 2, 86, 24}, "Home", B_HOME, ui::CYAN, 1);
}
void pager(int index, int count) {
  char number[24];
  snprintf(number, sizeof(number), "%d / %d", index < 0 || !count ? 0 : index + 1, count);
  text(150, 10, number, 1, ui::MUTED);
  addBtn({4, 78, 74, 33}, "Prev", B_PREV, ui::VIOLET, 1, count > 0 && index != 0);
  addBtn({82, 78, 74, 33}, "Next", B_NEXT, ui::VIOLET, 1, count > 0 && index < count-1);
}
void line(int y, const char *s, uint16_t color=ui::TEXT) {
  g().setTextColor(color); g().setTextSize(1); g().setCursor(8,y);
  wifi_ui_detail::printSsid(g(), s, 50);
}
void clearPage() {
  page_.clear(); selected_ = 0;
  resetProfile();
  resetAccount();
}
void clearSession() {
  panel::logout();
  awaiting_ = Reply::NONE;
  signedIn_ = admin_ = mayEdit_ = mayViewGames_ = false;
  memset(email_,0,sizeof(email_));
  kb_.wipe(); clearPage();
}
void message(const char *heading, const char *detail, bool lock = false) {
  if (lock) clearSession();
  if (playerMode_) { playerMessage(heading,detail); return; }
  go(Screen::MESSAGE);
  header(heading);
  text(8, 58, detail, 1, ui::TEXT);
  if (signedIn_) tile(4, "Home", B_HOME);
  else tile(4, "Sign in", B_SIGN_IN);
  tile(5, signedIn_ ? "Sign out" : "Close", B_EXIT, ui::CORAL);
  drawButtons();
}
void home() {
#ifdef ESCAPE_CLOUD
  go(Screen::MENU);                      // cloud build: Wi-Fi settings are the touchscreen's home
  return;
#endif
  if (awaiting_==Reply::SCAN_STATUS) { leaveScan_=true; return; }
  bool cancel = scanning_;
  clearPage();
  if (cancel) request("cancelScan", Reply::CANCEL_SCAN);
  else go(Screen::HOME);
}
void drawHome() {
  header(admin_ ? "Administration" : "My dashboard");
  addBtn({226,2,90,24}, "Sign out", B_EXIT, ui::CORAL,1);
  line(45,email_,ui::MUTED);
  tile(0,admin_ || mayEdit_ ? "Players" : "Profiles",B_PROFILES);
  tile(1,"History",B_HISTORY,ui::CYAN,mayViewGames_);
  if (admin_) {
    line(76,"Manage access, game presets and console settings.");
    tile(2,"Users",B_USERS,ui::VIOLET);
    tile(3,"Audit log",B_EVENTS,ui::VIOLET);
    tile(4,"Game timers",B_TIMES,ui::GREEN);
    tile(5,"Wi-Fi",B_WIFI,ui::GREEN);
  } else {
    line(76,"Only data available to your account is shown.");
    tile(4,"Sign out",B_EXIT,ui::CORAL);
  }
  drawButtons();
}

void confirm(uint8_t action, const char *heading, const char *target, const char *detail = "") {
  origin_=screen_;
  action_=action;
  go(Screen::CONFIRM);
  header(heading);
  line(58,target);
  if (strlen(target)>50) line(69,target+48);
  line(87,detail,ui::AMBER);
  tile(4,"Cancel",B_NO);
  tile(5,"Confirm",B_YES,ui::CORAL);
  drawButtons();
}
void editField(uint8_t action, const char *heading, const char *initial, uint8_t limit, bool digits = false) {
  origin_=screen_;
  action_=action;
  go(Screen::EDIT);
  kb_.open(g(),heading,limit,false,initial,digits ? TftKeyboard::Mode::SYMBOLS : TftKeyboard::Mode::LOWER);
}
void fieldResult(TftKeyboard::Result result) {
  if (result==TftKeyboard::Result::CANCEL) {
    kb_.wipe();
    if (screen_==Screen::EDIT) go(origin_);
    else closeRequested_=true;
    return;
  }
  const char *s=kb_.text();
  if (screen_==Screen::SIGN_IN) {
    if (!*s || !strchr(s,'@')) { go(Screen::SIGN_IN); return; }
    strlcpy(email_,s,sizeof(email_));
    go(Screen::SECRET);
    return;
  }
  if (screen_==Screen::SECRET) {
    JsonDocument body;
    body["op"]="login";
    body["email"]=(const char *)email_;
    body["password"]=s;
    submit(body,Reply::LOGIN);
    kb_.wipe();
    return;
  }
  if (origin_==Screen::PROFILES) {
    if (!*s) { kb_.open(g(),"Enter a name",18,false); return; }
    strlcpy(profileName_,s,sizeof(profileName_));
    kb_.wipe();
    if (selected_<0 && !scanning_) { startScan(); return; }
  } else if (origin_==Screen::USERS) {
    if (action_==B_NAME) strlcpy(accountName_,s,sizeof(accountName_));
    else strlcpy(accountEmail_,s,sizeof(accountEmail_));
  } else if (origin_==Screen::TIMES) {
    int seconds=atoi(s);
    if (strspn(s,"0123456789")!=strlen(s) || seconds<30 || seconds>3600) {
      kb_.open(g(),"Enter 30 to 3600 seconds",4,false,"",TftKeyboard::Mode::SYMBOLS);
      return;
    }
    page_[timerKey(action_)]=seconds;
  }
  kb_.wipe();
  go(origin_);
}

void request(const char *op, Reply reply, bool confirmed=false) {
  JsonDocument body;
  body["op"]=op;
  if (confirmed) body["confirm"]=true;
  submit(body,reply);
}
void submit(JsonDocument &body, Reply reply) {
  if (!panel::online() || (!signedIn_ && reply!=Reply::LOGIN && reply!=Reply::PLAYER) ||
      awaiting_!=Reply::NONE || panel::busy() || body.overflowed() || !panel::send(body)) {
    message("Request unavailable","Sign in and try again.",true);
    return;
  }
  awaiting_=reply;
  requestedAt_=millis();
  if (reply==Reply::SCAN_STATUS) return;
  go(Screen::WAIT);
  header(reply==Reply::LOGIN ? "Signing in" : "Please wait");
  line(84,"Checking with the service...",ui::MUTED);
  if (reply==Reply::PLAYER) return;      // answers or times out by itself
  tile(5,signedIn_ ? "Sign out" : "Close",B_EXIT,ui::CORAL);
  drawButtons();
}
void pollService(uint32_t now) {
  if (!panel::online() && (signedIn_ || awaiting_!=Reply::NONE || isKeyboard())) {
    message("Connection lost","Reconnect and sign in to continue.",true);
    return;
  }
  if (awaiting_!=Reply::NONE && now-requestedAt_>=20000) {
    message("Timed out","Check changes before trying again.",true);
    return;
  }
  if (!signedIn_ && awaiting_==Reply::NONE) return;
  JsonDocument d;
  if (!panel::take(d)) return;
  const Reply reply=awaiting_;
  awaiting_=Reply::NONE;
  if (d["expired"] | false) {
    message("Session ended","Sign in again to continue.",true);
    return;
  }
  if (reply==Reply::NONE) return;
  if (d["error"].is<const char *>()) {
    if (reply==Reply::PLAYER) { playerDeclined(d); return; }
    message("Request declined", d["error"].as<const char *>(), reply==Reply::LOGIN);
    return;
  }
  switch (reply) {
    case Reply::LOGIN: {
      const char *role=d["role"] | "";
      admin_=!strcmp(role,"admin");
      bool facilitator=!strcmp(role,"facilitator"), player=!strcmp(role,"player");
      if (!admin_ && !facilitator && !player) { message("Access denied","Invalid account.",true); return; }
      signedIn_=true;
      mayEdit_=admin_;
      mayViewGames_=admin_ || player;
      if (facilitator) for (JsonVariantConst p : d["permissions"].as<JsonArrayConst>()) {
        if (p=="players") mayEdit_=true;
        if (p=="sessions") mayViewGames_=true;
      }
#ifdef ESCAPE_CLOUD
      go(Screen::MENU);                  // cloud build: the touchscreen serves Wi-Fi settings only
#else
      go(Screen::HOME);
#endif
      break;
    }
    case Reply::PLAYER: playerAccepted(d); break;
    case Reply::DIRECTORY:
      page_=static_cast<JsonDocument&&>(d);
      selectProfile(page_["players"].size() ? 0 : -1);
      break;
    case Reply::ACCOUNTS:
      page_=static_cast<JsonDocument&&>(d);
      selectAccount(0);
      break;
    case Reply::LINKS: loadAssignments(d); break;
    case Reply::HISTORY: case Reply::AUDIT: case Reply::SETTINGS:
      page_=static_cast<JsonDocument&&>(d);
      selected_=0;
      go(reply==Reply::HISTORY ? Screen::SESSION_LOG : reply==Reply::AUDIT ? Screen::EVENTS : Screen::TIMES);
      break;
    case Reply::SCAN: case Reply::SCAN_STATUS: scanResponse(reply,d); break;
    case Reply::CANCEL_SCAN: go(Screen::HOME); break;
    case Reply::NETWORKS: scanWaiting_=true; scroll_=0; go(Screen::LIST); break;
    case Reply::NETWORK: go(Screen::MENU); break;
    case Reply::CONNECT: sawTrying_=false; connectStart_=millis(); go(Screen::CONNECTING); break;
    case Reply::HOTSPOT: go(Screen::HOTSPOT); break;
    case Reply::CREATED: case Reply::SAVED:
      clearPage();
      message("Saved",reply==Reply::CREATED ? "Use password reset on the website to sign in." : "The service confirmed the change.");
      break;
    default: break;
  }
}

void panelButton(uint8_t id) {
  if (id==B_YES || id==B_NO) {
    if (screen_!=Screen::CONFIRM) return;
    if (id==B_NO) {
      kb_.wipe();
      go(action_==B_RETRY ? Screen::MENU : origin_);
      return;
    }
    if (origin_==Screen::PROFILES) saveProfile();
    else if (origin_==Screen::USERS && admin_) saveAccount();
    else if (origin_==Screen::TIMES && admin_) requestTimers();
    else if (origin_==Screen::SESSION_LOG && admin_) deleteSession();
    else if (admin_) {
      JsonDocument body;
      body["confirm"]=true;
      if (action_==B_RETRY) {
        body["op"]="wifiConnect";
        body["ssid"]=(const char *)ssid_;
        body["password"]=kb_.text();
        submit(body,Reply::CONNECT);
        kb_.wipe();
      } else if (action_==B_HOTSPOT || action_==B_STOP_AP) {
        body["op"]="wifiHotspot";
        body["on"]=action_==B_HOTSPOT;
        submit(body,action_==B_HOTSPOT ? Reply::HOTSPOT : Reply::NETWORK);
      }
    }
    return;
  }
  switch (screen_) {
    case Screen::HOME:
      if (id==B_HISTORY && mayViewGames_) history();
      if (id==B_PROFILES) request("players",Reply::DIRECTORY);
      if (!admin_) break;
      if (id==B_USERS) request("users",Reply::ACCOUNTS);
      if (id==B_EVENTS) request("audit",Reply::AUDIT);
      if (id==B_TIMES) request("settings",Reply::SETTINGS);
      if (id==B_WIFI) request("wifiStatus",Reply::NETWORK);
      break;
    case Screen::PROFILES: profileButton(id); break;
    case Screen::USERS: case Screen::USER_LINKS: if (admin_) accountButton(id); break;
    case Screen::SESSION_LOG: case Screen::EVENTS: historyButton(id); break;
    case Screen::TIMES:
      if (!admin_) break;
      if (id==B_SAVE) confirm(id,"Change game timers?","Applies to future games.");
      else if (id>=B_STANDARD && id<=B_EXPERT) {
        char value[8]; snprintf(value,sizeof(value),"%u",page_[timerKey(id)] | 0u);
        editField(id,"Time limit (30-3600 seconds)",value,4,true);
      }
      break;
    default: break;
  }
}

const char *timerKey(uint8_t id) {
  return id==B_STANDARD ? "standard" : id==B_ADVANCED ? "advanced" : "expert";
}
void drawTimers() {
  title("Game timers");
  line(40,"Game time of each level. Tap Edit to change it.");
  for (int i=0;i<3;i++) {
    uint8_t id=B_STANDARD+i;
    const int y=67+i*42;
    static const char *const LEVEL_LABEL[]={"1 Easy","2 Medium","3 Hard"};   // 7x7, 9x9, 11x11
    text(8,y+9,LEVEL_LABEL[i],2,ui::TEXT);
    char value[18];
    snprintf(value,sizeof(value),"%u sec",page_[timerKey(id)] | 0u);
    text(123,y+9,value,2,ui::GREEN);
    addBtn({222,int16_t(y),94,34},"Edit",id);
  }
  tile(5,"Save",B_SAVE,ui::GREEN);
  drawButtons();
}
void requestTimers() {
  JsonDocument body;
  body["op"]="settingsSave"; body["confirm"]=true;
  body["version"]=page_["version"];
  for (int id=B_STANDARD; id<=B_EXPERT; ++id) body[timerKey(id)]=page_[timerKey(id)];
  submit(body,Reply::SAVED);
}
