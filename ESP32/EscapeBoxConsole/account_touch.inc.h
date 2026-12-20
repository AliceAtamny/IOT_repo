// Account editing is separate from profile editing. UID and assignment data
// come from the service; only name and email use free-text entry.
enum class AccountRole : uint8_t { PLAYER, FACILITATOR, ADMIN };
AccountRole accountRole_ = AccountRole::PLAYER;
char accountName_[19] = "", accountEmail_[64] = "";
char linked_[16][23] = {};
uint8_t linkedCount_ = 0;
bool allowProfiles_ = false, allowSessions_ = false, accountActive_ = true;
JsonDocument choices_;
int choice_ = 0;

void resetAccount() {
  accountName_[0]=accountEmail_[0]=0;
  linkedCount_=0;
  allowProfiles_=allowSessions_=false;
  accountActive_=true;
  accountRole_=AccountRole::PLAYER;
  choices_.clear();
}
JsonObjectConst account() {
  if (selected_<0) return {};
  return page_["users"][selected_].as<JsonObjectConst>();
}
const char *roleName() const {
  if (accountRole_==AccountRole::ADMIN) return "admin";
  if (accountRole_==AccountRole::FACILITATOR) return "facilitator";
  return "player";
}
void selectAccount(int index) {
  resetAccount(); selected_=index;
  JsonObjectConst u=account();
  if (u) {
    strlcpy(accountName_,u["name"] | "",sizeof(accountName_));
    strlcpy(accountEmail_,u["email"] | "",sizeof(accountEmail_));
    accountActive_=u["active"] | false;
    if (u["role"]=="admin") accountRole_=AccountRole::ADMIN;
    else if (u["role"]=="facilitator") {
      accountRole_=AccountRole::FACILITATOR;
      for (JsonVariantConst id : u["assigned"].as<JsonArrayConst>()) {
        if (linkedCount_<16) strlcpy(linked_[linkedCount_++],id | "",23);
      }
      for (JsonVariantConst grant : u["permissions"].as<JsonArrayConst>()) {
        if (grant=="players") allowProfiles_=true;
        if (grant=="sessions") allowSessions_=true;
      }
    } else if (u["playerId"].is<const char*>()) strlcpy(linked_[linkedCount_++],u["playerId"].as<const char*>(),23);
  }
  go(Screen::USERS);
}
void drawAccount() {
  title("Users");
  pager(selected_,page_["users"].size());
  addBtn({162,78,154,33},"New user",B_NEW,ui::GREEN,1);
  text(8,34,*accountName_ ? accountName_ : "New account",2);
  line(54,accountEmail_,ui::MUTED);
  line(66,accountRole_==AccountRole::FACILITATOR ? "Set permissions and players under Access." :
      accountRole_==AccountRole::PLAYER ? linkedCount_ ? linked_[0] : "Choose a profile under Access." :
      "Admin has full access.",ui::AMBER);
  addBtn({4,116,101,37},"Name",B_NAME);
  addBtn({110,116,101,37},"Email",B_EMAIL);
  addBtn({216,116,100,37},accountActive_ ? "Active" : "Inactive",B_ACTIVE,ui::AMBER,1);
  addBtn({4,157,152,37},roleName(),B_ROLE,ui::VIOLET);
  addBtn({162,157,154,37},"Access",B_LINKS,ui::VIOLET,2,accountRole_!=AccountRole::ADMIN);
  tile(4,"Delete",B_DELETE,ui::CORAL,selected_>=0);
  tile(5,"Save",B_SAVE,ui::GREEN);
  drawButtons();
}
void loadAssignments(JsonDocument &d) {
  choices_=static_cast<JsonDocument&&>(d);
  choice_=0;
  go(Screen::USER_LINKS);
}
const char *choiceId() {
  return choices_["players"][choice_]["id"] | "";
}
int linkIndex() {
  for (int i=0;i<linkedCount_;i++) if (!strcmp(linked_[i],choiceId())) return i;
  return -1;
}
void drawAssignments() {
  title("Access");
  int count=choices_["players"].size();
  pager(choice_,count);
  text(8,34,choices_["players"][choice_]["name"] | "No profiles",2);
  line(56,choiceId(),ui::MUTED);
  bool linked=linkIndex()>=0;
  bool facilitator=accountRole_==AccountRole::FACILITATOR;
  addBtn({162,78,154,33},linked ? facilitator ? "Unassign" : "Linked" : facilitator ? "Assign" : "Link",
         B_ASSIGN,linked ? ui::GREEN : ui::CYAN,2,count>0 && (facilitator || !linked));
  if (facilitator) {
    line(125,"Permissions for all assigned players");
    tile(2,allowProfiles_ ? "Players on" : "Players off",B_ALLOW_PROFILES,allowProfiles_ ? ui::GREEN : ui::AMBER);
    tile(3,allowSessions_ ? "Sessions on" : "Sessions off",B_ALLOW_SESSIONS,allowSessions_ ? ui::GREEN : ui::AMBER);
  } else {
    line(134,"Each account can link to one profile.");
    line(162,linkedCount_ ? linked_[0] : "No linked profile",ui::AMBER);
  }
  tile(5,"Done",B_LINK_DONE,ui::GREEN);
  drawButtons();
}
void toggleLink() {
  int i=linkIndex();
  if (accountRole_==AccountRole::PLAYER) linkedCount_=0;
  if (i>=0 && accountRole_==AccountRole::FACILITATOR) {
    --linkedCount_;
    if (i!=linkedCount_) strcpy(linked_[i],linked_[linkedCount_]);
  } else if (*choiceId() && linkedCount_<16) strlcpy(linked_[linkedCount_++],choiceId(),23);
}
void accountButton(uint8_t id) {
  if (screen_==Screen::USER_LINKS) {
    switch (id) {
      case B_PREV: --choice_; break;
      case B_NEXT: ++choice_; break;
      case B_ASSIGN: toggleLink(); break;
      case B_ALLOW_PROFILES: allowProfiles_=!allowProfiles_; break;
      case B_ALLOW_SESSIONS: allowSessions_=!allowSessions_; break;
      case B_LINK_DONE: choices_.clear(); go(Screen::USERS); return;
      default: return;
    }
    go(Screen::USER_LINKS);
    return;
  }
  switch (id) {
    case B_PREV: selectAccount(selected_<0 ? int(page_["users"].size())-1 : selected_-1); break;
    case B_NEXT: selectAccount(selected_+1); break;
    case B_NEW: selectAccount(-1); editField(B_NAME,"New user name (1-18)","",18); break;
    case B_NAME: editField(id,"User name (1-18)",accountName_,18); break;
    case B_EMAIL: editField(id,"User email",accountEmail_,63); break;
    case B_ROLE:
      accountRole_=accountRole_==AccountRole::PLAYER ? AccountRole::FACILITATOR :
                   accountRole_==AccountRole::FACILITATOR ? AccountRole::ADMIN : AccountRole::PLAYER;
      allowProfiles_=allowSessions_=false;
      linkedCount_=0;
      go(Screen::USERS);
      break;
    case B_LINKS: request("players",Reply::LINKS); break;
    case B_ACTIVE: accountActive_=!accountActive_; go(Screen::USERS); break;
    case B_DELETE: confirm(id,"Delete account?",account()["email"] | "",
                            "Retires its linked card. History is kept."); break;
    case B_SAVE:
      if (accountRole_==AccountRole::PLAYER && !linkedCount_) request("players",Reply::LINKS);
      else confirm(id,!accountActive_ ? "Save inactive account?" :
                      accountRole_==AccountRole::ADMIN ? "Grant full admin access?" :
                      accountRole_==AccountRole::FACILITATOR ? "Save facilitator?" : "Save player?",
                   accountEmail_,"Unlinking retires the previous card.");
      break;
    default: break;
  }
}
void saveAccount() {
  JsonDocument body;
  const bool deleting=action_==B_DELETE, creating=selected_<0;
  body["op"]=deleting ? "userDelete" : creating ? "userCreate" : "userSave";
  body["version"]=page_["version"]; body["confirm"]=true;
  if (!creating) body["uid"]=account()["uid"];
  if (!deleting) {
    body["name"]=(const char *)accountName_;
    body["email"]=(const char *)accountEmail_;
    body["active"]=accountActive_;
    body["role"]=roleName();
    if (accountRole_==AccountRole::PLAYER && linkedCount_) body["playerId"]=(const char *)linked_[0];
    if (accountRole_==AccountRole::FACILITATOR) {
      JsonArray assigned=body["assigned"].to<JsonArray>();
      for (unsigned i=0; i<linkedCount_; ++i) assigned.add((const char *)linked_[i]);
      JsonArray grant=body["permissions"].to<JsonArray>();
      if (allowProfiles_) grant.add("players");
      if (allowSessions_) grant.add("sessions");
    }
  }
  submit(body,creating ? Reply::CREATED : Reply::SAVED);
}
