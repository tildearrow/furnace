/**
 * Furnace Tracker - multi-system chiptune tracker
 * Copyright (C) 2021-2026 tildearrow and contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include "../export.h"

#include <thread>

// Atari Lynx (Mikey) register stream export.
// see doc/7-systems/lynx.md for the stream format.
class DivExportLynx: public DivROMExport {
  DivEngine* e;
  std::thread* exportThread;
  DivROMExportProgress progress[2];
  bool running, failed, mustAbort;
  void run();
  public:
    bool go(DivEngine* e);
    bool isRunning();
    bool hasFailed();
    void abort();
    void wait();
    DivROMExportProgress getProgress(int index=0);
    DivExportLynx():
      e(NULL),
      exportThread(NULL),
      running(false),
      failed(false),
      mustAbort(false) {}
    ~DivExportLynx() {}
};
