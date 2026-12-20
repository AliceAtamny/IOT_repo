// Included inside WifiSettingsUi to reuse its existing touch dispatcher and keyboard.
enum PlayerButton : uint8_t {
  P_OPEN=40,P_PREV,P_NEXT,P_NEW,P_NAME,P_LEVEL,P_SCAN,P_SAVE,P_REVOKE,
  P_ACTIVE,P_DELETE,P_CANCEL,P_CONFIRM,P_LOCAL,P_CLOUD
};
players::Request draft_{};
int selected_=0;
bool playerPin_=false;
const char *notice_="";
const char *confirm_=nullptr;
uint32_t drawnToken_=0;
const char *drawnHint_=nullptr;
void cancelPlayerScan() {
  if (draft_.token && players::scan.token==draft_.token) players::scan={};
  draft_.token=0;
}
void selectPlayer(int index) {
  using namespace players;
  cancelPlayerScan();
  draft_={};
  draft_.version=generation;
  draft_.level=1;
  selected_=index;
  if (index>=0 && index<cache.dir.count) {
    const Profile &p=cache.dir.rows[index];
    strcpy(draft_.name,p.name);
    strcpy(draft_.id,p.id);
    draft_.level=p.level;
  } else selected_=-1;
  confirm_=nullptr;
  notice_="";
  go(Screen::PLAYERS);
}
void drawPlayers() {
  using namespace players;
  header("Players");
  drawnToken_=generation;
  drawnHint_=draft_.token ? scanText() : summary();
  text(8,34,*notice_ ? notice_ : drawnHint_,1,ui::AMBER);
  bool existing=*draft_.id;
  int i=cache.dir.find(draft_.id);
  const Profile *p=i>=0 ? &cache.dir.rows[i] : nullptr;
  text(8,49,*draft_.name ? draft_.name : "New player",2);
  text(8,70,existing ? draft_.id : "Enter name, scan card, confirm");
  if (confirm_) {
    text(8,99,confirm_,2,ui::CORAL);
    addBtn({6,158,150,42},"Confirm",P_CONFIRM,ui::GREEN);
    addBtn({164,158,150,42},"Cancel",P_CANCEL);
  } else if (cache.conflict) {
    text(8,94,"The other copy will be discarded.");
    addBtn({6,128,150,40},"Keep local",P_LOCAL);
    addBtn({164,128,150,40},"Keep cloud",P_CLOUD);
    addBtn({6,184,150,40},"Back",B_BACK);
  } else {
    if (p) text(166,70,p->active ? (*p->card ? "Active / card" : "Active / no card") : "Inactive");
    addBtn({222,2,94,24},"Back",B_BACK,ui::CYAN,1);
    addBtn({4,84,74,34},"Prev",P_PREV);
    addBtn({82,84,74,34},"Next",P_NEXT);
    addBtn({160,84,156,34},"New player",P_NEW,ui::GREEN);
    addBtn({4,122,100,34},"Name",P_NAME);
    addBtn({109,122,100,34},draft_.level==1 ? "300 s" : draft_.level==2 ? "240 s" : "180 s",P_LEVEL);
    addBtn({214,122,102,34},"Scan",P_SCAN);
    addBtn({4,160,152,34},"Confirm",P_SAVE,ui::GREEN);
    addBtn({164,160,152,34},"Revoke",P_REVOKE,ui::AMBER,2,p && *p->card);
    addBtn({4,198,152,34},p && p->active ? "Deactivate" : "Activate",P_ACTIVE,ui::VIOLET,2,p);
    // Ten button slots plus Delete.
    addBtn({164,198,152,34},"Delete",P_DELETE,ui::CORAL,2,p);
  }
  drawButtons();
}
void playerAction(uint8_t b) {
  using namespace players;
  notice_="";
  if (b==P_OPEN) {
    if (!physical_) { selectPlayer(0); return; }
    playerPin_=true;
    go(Screen::PIN);
    return;
  }
  if (draft_.version!=generation && b!=P_CANCEL) {
    selectPlayer(0); notice_="Directory changed. Review and retry"; go(Screen::PLAYERS); return;
  }
  int n=cache.dir.count;
  int i=cache.dir.find(draft_.id);
  switch (b) {
    case P_PREV: selectPlayer(selected_<=0 ? n-1 : selected_-1); return;
    case P_NEXT: selectPlayer(selected_+1>=n ? 0 : selected_+1); return;
    case P_NEW: selectPlayer(-1); go(Screen::PLAYER_NAME); return;
    case P_NAME: go(Screen::PLAYER_NAME); return;
    case P_LEVEL: draft_.level=draft_.level%3+1; break;
    case P_CANCEL: selectPlayer(selected_); return;
    case P_SCAN:
      draft_.token= draft_.token ? draft_.token : (esp_random() | 1);
      strcpy(draft_.op,"scan");
      if (const char *err=apply(draft_)) { notice_=err; cancelPlayerScan(); }
      break;
    case P_DELETE: confirm_="Delete this player?"; strcpy(draft_.op,"delete"); break;
    case P_REVOKE: confirm_="Revoke card?"; strcpy(draft_.op,"revoke"); break;
    case P_ACTIVE:
      confirm_="Change active status?";
      strcpy(draft_.op,i>=0 && cache.dir.rows[i].active ? "disable" : "enable"); break;
    case P_LOCAL: confirm_="Overwrite cloud copy?"; strcpy(draft_.op,"local"); break;
    case P_CLOUD: confirm_="Discard local changes?"; strcpy(draft_.op,"cloud"); break;
    case P_SAVE: strcpy(draft_.op,*draft_.id ? "save" : "create"); break;
  }
  if (b==P_CONFIRM || b==P_SAVE) {
    if (b==P_CONFIRM) cancelPlayerScan();
    confirm_=nullptr;
    if (const char *err=apply(draft_)) notice_=err;
    else {
      selectPlayer(i<0 ? cache.dir.count-1 : i);
      notice_="Saved locally";
    }
  }
  go(Screen::PLAYERS);
}
