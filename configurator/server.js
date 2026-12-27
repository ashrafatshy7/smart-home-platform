// npm start, then open http://localhost:4400
import path from 'node:path';

import { createApp } from './lib/app.js';
import { BoardStore, connectedBoards } from './lib/boards.js';
import { Builder } from './lib/build.js';

const here = import.meta.dirname;
const port = Number(process.env.PORT) || 4400;
const source = path.join(here, '../esp32c6/smart_home_controller');
const builder = new Builder({ source, buildDir: path.join(here, '.build') });

createApp({
  store: new BoardStore(path.join(here, 'boards')),
  builder,
  source,
  publicDir: path.join(here, 'public'),
  listBoards: connectedBoards,
}).listen(port, '127.0.0.1', () => console.log(`http://localhost:${port}`));
