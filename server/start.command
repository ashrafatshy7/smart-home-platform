#!/bin/zsh
# Double-click to run the development server on this Mac (the same as "npm run dev").
# To stop it: Control-C in the window that opens.
cd "${0:A:h}" || exit 1
export PATH="/opt/homebrew/bin:/usr/local/bin:$PATH"

fail() {
  echo "\n$1"
  read -sk 1 "?Press any key to finish."
  echo
  exit 1
}

command -v npm >/dev/null || fail "Node.js is not installed (https://nodejs.org, version 22 or newer)."
[[ -f .env.development ]] || fail "The file .env.development is missing. .env.example explains what goes in it."

# Only one server may run at a time.
lsof -nP -iTCP:3000 -sTCP:LISTEN >/dev/null 2>&1 && fail "Port 3000 is already in use. The server is probably running in another window."

# The first run, or the list of packages changed.
if [[ ! -d node_modules || package-lock.json -nt node_modules/.package-lock.json ]]; then
  npm install || fail "npm install failed."
fi

npm run dev || fail "The server stopped with an error."
