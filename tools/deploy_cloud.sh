#!/bin/sh
# One command: accounts + roles, rules test, deploy of the website on Firebase Hosting.
#   sh tools/deploy_cloud.sh
# Optional: ADMIN_EMAIL=... FACILITATOR_EMAIL=... DEVICE_EMAIL=... PROJECT=... SKIP_RULES_TEST=1 sh tools/deploy_cloud.sh
# Asks you only for the Google sign-in (firebase login). No password is typed,
# shown or stored by this script (the device password goes to a private file).
set -e
cd "$(dirname "$0")/.."
ADMIN_EMAIL=${ADMIN_EMAIL:-a.f.e1.warezmi.123@gmail.com}
FACILITATOR_EMAIL=${FACILITATOR_EMAIL:-a.f.e1.warezmi.123+facilitator@gmail.com}
DEVICE_EMAIL=${DEVICE_EMAIL:-a.f.e1.warezmi.123+console@gmail.com}
PROJECT=${PROJECT:-escaperoomgroup6}
FB="npx -y firebase-tools@13"

echo "== 1/4 Accounts, roles and site settings"
(cd backend && npm ci --no-audit --no-fund --silent && npm run --silent cloud-setup -- --create "$ADMIN_EMAIL" "$FACILITATOR_EMAIL" "$DEVICE_EMAIL")

echo "== 2/4 Firebase rules test (local emulator)"
# macOS has a /usr/bin/java stub even without Java, so ask Java itself.
if [ -n "$SKIP_RULES_TEST" ]; then
  echo "   Skipped (SKIP_RULES_TEST is set)."
elif java -version >/dev/null 2>&1; then
  $FB emulators:exec --only database --project demo-escape "cd backend && node --test test-rules-cloud.js"
else
  echo "   Java is not installed: rules test skipped. To run it later: brew install openjdk, then run this script again."
fi

echo "== 3/4 Google sign-in for deploying (a browser window opens)"
$FB login

echo "== 4/4 Deploy website and rules to $PROJECT"
$FB deploy --only hosting,database --project "$PROJECT"

echo
echo "Done. Sign-in page: https://$PROJECT.web.app/settings.html"
echo "Set the facilitator and admin passwords from the emails Firebase sent (only for accounts created now)."
