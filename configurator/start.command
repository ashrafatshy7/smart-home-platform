#!/bin/zsh
# Double-click to run the configurator (npm start) and open its page in the browser.
# To stop it: Control-C in the window that opens.
cd "${0:A:h}" || exit 1
export PATH="/opt/homebrew/bin:/usr/local/bin:$PATH"
export PORT=4400
page="http://localhost:$PORT"

fail() {
  echo "\n$1"
  read -sk 1 "?Press any key to finish."
  echo
  exit 1
}

command -v npm >/dev/null || fail "Node.js is not installed (https://nodejs.org, version 22 or newer)."

# Already running in another window: only open the page.
if lsof -nP -iTCP:$PORT -sTCP:LISTEN >/dev/null 2>&1; then
  echo "Port $PORT is already in use, so the configurator is probably running. Opening $page"
  open "$page"
  exit
fi

# Opens the page as soon as the server answers.
(for i in {1..50}; do curl -s -o /dev/null "$page" && { open "$page"; break }; sleep 0.2; done) &

npm start || fail "The configurator stopped with an error."
