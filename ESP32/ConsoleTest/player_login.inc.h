// Included inside WifiSettingsUi. Player login with a username and password
// (no chip): two keyboard pages, then the gateway checks them. Nothing is kept
// on the console and the player gets no access to the settings screens.
bool playerMode_ = false, closeAfterCal_ = false;
uint32_t messageAt_ = 0;                // every message stays 5 s, then back to Chip / Password
char playerUser_[65] = "", playerFound_[23] = "";

/* Is the typed name in the console's copy of /playerDirectory? Case and spaces
 * around it are ignored. An email is not in the directory: the gateway checks it. */
bool playerListed(const char *typed) {
  while (*typed == ' ') typed++;
  size_t n = strlen(typed);
  while (n && typed[n - 1] == ' ') n--;
  if (memchr(typed, '@', n)) return true;
  for (int i = 0; i < players::cache.dir.count; i++) {
    const char *name = players::cache.dir.rows[i].name;
    if (strlen(name) == n && !strncasecmp(name, typed, n)) return true;
  }
  return false;
}

void playerField(TftKeyboard::Result result) {
  const bool secret = screen_ == Screen::PLAYER_PASS;
  if (result == TftKeyboard::Result::BACK) { closeRequested_ = true; return; }   // to Chip / Password
  if (result == TftKeyboard::Result::CANCEL) {
    kb_.wipe();
    if (secret) go(Screen::PLAYER_NAME);
    else closeRequested_ = true;
    return;
  }
  const char *s = kb_.text();
  if (!s[strspn(s, " ")]) { go(screen_); return; }       // nothing typed
  if (!secret) {
    strlcpy(playerUser_, s, sizeof(playerUser_));
    kb_.wipe();
    if (playerListed(playerUser_)) go(Screen::PLAYER_PASS);
    else {
      players::refresh();                // read the list again, in case the player was just added
      playerNotFound();
    }
    return;
  }
  JsonDocument body;
  body["op"] = "playerLogin";
  body["username"] = (const char *)playerUser_;
  body["password"] = s;
  submit(body, Reply::PLAYER);
  kb_.wipe();
}

void playerMessage(const char *heading, const char *detail, const char *detail2 = "") {
  go(Screen::MESSAGE);
  header("Player login");
  text(8, 50, heading, 2, ui::CORAL);
  line(84, detail);
  line(100, detail2, ui::MUTED);
  messageAt_ = millis();
}

void playerNotFound() {
  Serial.println("[LOGIN] refused: UNKNOWN_PLAYER");
  playerMessage("Player not found", playerUser_, "is not in the system. Check the spelling.");
}

void playerDeclined(const JsonDocument &d) {
  const char *code = d["code"] | "";
  if (!strcmp(code, "UNKNOWN_PLAYER")) { playerNotFound(); return; }
  Serial.printf("[LOGIN] refused: %s\n", *code ? code : "service");
  if (!strcmp(code, "WRONG_PASSWORD"))
    playerMessage("Wrong password", "This player exists, but the password is wrong.", "Try again, or ask an administrator to reset it.");
  else if (!strcmp(code, "NAME_NOT_UNIQUE"))
    playerMessage("Name used twice", "Several players have this name.", "Type your email instead of your name.");
  else if (!strcmp(code, "NO_LOGIN"))
    playerMessage("No password yet", "This player has no password login.", "Use the chip, or ask an administrator.");
  else if (!strcmp(code, "PLAYER_INACTIVE"))
    playerMessage("Player not active", "Ask an administrator to activate this player.");
  else playerMessage("Cannot log in", d["error"] | "Try again later.");
}

void playerAccepted(const JsonDocument &d) {
  const char *id = d["player"]["id"] | "";
  if (strlen(id) != 22) { playerMessage("Cannot log in", "Unexpected answer from the service."); return; }
  strlcpy(playerFound_, id, sizeof(playerFound_));
  closeRequested_ = true;
}
