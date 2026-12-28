#!/bin/zsh
# Double-click to build the app and run it on an iPhone (npx expo run:ios --device).
# Choose the iPhone with the arrow keys and Return. To stop: Control-C in the window that opens.
cd "${0:A:h}" || exit 1
export PATH="/opt/homebrew/bin:/usr/local/bin:$PATH"
export LANG=en_US.UTF-8 LC_ALL=en_US.UTF-8 # pod install fails without it

fail() {
  echo "\n$1"
  read -sk 1 "?Press any key to finish."
  echo
  exit 1
}

command -v npx >/dev/null || fail "Node.js is not installed (https://nodejs.org)."

# The first run, or the list of packages changed.
if [[ ! -d node_modules || package-lock.json -nt node_modules/.package-lock.json ]]; then
  npm install || fail "npm install failed."
fi

npx expo run:ios --device || fail "The app did not run. The reason is above."
