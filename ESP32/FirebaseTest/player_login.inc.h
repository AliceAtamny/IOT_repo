// Included inside WifiSettingsUi. Player login with a username and password
// (no chip): two keyboard pages, then the password is checked: by the gateway,
// or in the ESCAPE_CLOUD build against the hash in Firebase (player_password.h).
// Nothing is kept on the console and the player gets no access to the settings.
bool playerMode_ = false, closeAfterCal_ = false;
uint32_t messageAt_ = 0;                // every message stays 5 s, then back to Chip / Password
int playerRow_ = -1, playerRows_ = 0;    // the listed player with the typed name, and how many have it
char playerUser_[65] = "", playerFound_[23] = "";

bool playerOnline() {
#ifdef ESCAPE_CLOUD
  return firebaseConnected();
#else
  return panel::online();
#endif
}

/* Is the typed name in the console's copy of /playerDirectory? Case and spaces
 * around it are ignored. An email is not in the directory: the gateway checks it. */
bool playerListed(const char *typed) {
  while (*typed == ' ') typed++;
  size_t n = strlen(typed);
  while (n && typed[n - 1] == ' ') n--;
#ifndef ESCAPE_CLOUD
  if (memchr(typed, '@', n)) return true;
#endif
  playerRow_ = -1; playerRows_ = 0;
  for (int i = 0; i < players::cache.dir.count; i++) {
    const char *name = players::cache.dir.rows[i].name;
    if (strlen(name) == n && !strncasecmp(name, typed, n)) { playerRow_ = i; playerRows_++; }
  }
  return playerRows_ > 0;
}

#ifdef ESCAPE_CLOUD
void playerCheck(const char *password) {
  // The player list can change while typing: look the name up again.
  if (!playerListed(playerUser_)) { playerNotFound(); return; }
  const players::Profile &p = players::cache.dir.rows[playerRow_];
  if (playerRows_ > 1) { playerMessage("Name used twice", "Several players have this name.", "Use the chip instead."); return; }
  if (!p.active) { playerMessage("Player not active", "Ask an administrator to activate this player."); return; }
  if (passwords::locked()) { playerMessage("Too many tries", "Password login is locked for a minute.", "Use the chip, or wait a moment."); return; }
  passwords::begin(p.id, password);
  go(Screen::WAIT);
  header("Player login");
  line(84, "Checking the password...", ui::MUTED);
}
void playerPoll() {
  using passwords::Check;
  if (screen_ != Screen::WAIT) return;
  const Check c = passwords::poll();
  if (c == Check::WAITING) return;
  passwords::cancel();
  lastTouchMs_ = millis();
  if (c == Check::OK) {
    strlcpy(playerFound_, passwords::player, sizeof(playerFound_));
    closeRequested_ = true;
    return;
  }
  Serial.printf("[LOGIN] refused: %s\n", c == Check::WRONG ? "WRONG_PASSWORD" : c == Check::NONE ? "NO_LOGIN" : "service");
  if (c == Check::WRONG) playerMessage("Wrong password", "This player exists, but the password is wrong.", "Try again, or use the chip.");
  else if (c == Check::NONE) playerMessage("No password yet", "This player has no password.", "Use the chip instead.");
  else playerMessage("Cannot log in", "The password could not be checked.", "Use the chip, or try again in a moment.");
}
#endif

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
#ifdef ESCAPE_CLOUD
  playerCheck(s);
#else
  JsonDocument body;
  body["op"] = "playerLogin";
  body["username"] = (const char *)playerUser_;
  body["password"] = s;
  submit(body, Reply::PLAYER);
#endif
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
