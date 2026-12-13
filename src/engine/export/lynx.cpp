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

// Atari Lynx (Mikey) music export.
//
// every subsong is played back in the engine and each register write to
// the Mikey audio block ($FD20-$FD50) is logged per tick and per row.
// the result is organized in tables:
//
//   song table -> order list per song (one pattern number per channel)
//   pattern    -> one sequence number per row
//   sequence   -> register writes and waits for one channel during one row
//
// sequences and patterns are deduplicated, and since register numbers in
// sequences are relative to the channel, channels share them as well.
// sequence commands:
//   $00-$0A vv     write vv to register index (see lynxRegToIndex)
//   $80-$FC        end of tick, then stay idle for (byte-$80) more ticks
//   $FF            end of sequence
//
// channels can be left out of the export (to keep them free for sound
// effects). the player never writes the registers of those channels, and
// only changes the bits of the music channels in $FD44 and $FD50.

#include "lynx.h"
#include "../engine.h"
#include "../ta-log.h"
#include <fmt/printf.h>
#include <vector>
#include <map>
#include <set>

#define LYNX_REG_FIRST 0x20
#define LYNX_REG_LAST 0x50
#define LYNX_MAX_WAIT 125
#define LYNX_MAX_PATTERN_ROWS 254
#define LYNX_MAX_PATTERN_ROWS_WIDE 126

// A single channel has 8 registers
#define MIKEY_VOLUME 0
#define MIKEY_FEEDBACK 1
#define MIKEY_DAC 2
#define MIKEY_SHIFTLO 3
#define MIKEY_RELOAD 4
#define MIKEY_CONTROL 5
#define MIKEY_COUNT 6
#define MIKEY_OTHER 7

// Mikey channels are at 0xFD20..0xFD3F
// As all sound operations stay in the same 256 address space we deal with
// the lo byte of the address only
#define MIKEY_CHAN_1_LO 0x20
#define MIKEY_CHAN_2_LO 0x28
#define MIKEY_CHAN_3_LO 0x30
#define MIKEY_CHAN_4_LO 0x38
#define MIKEY_ATT_1_LO 0x40
#define MIKEY_ATT_2_LO 0x41
#define MIKEY_ATT_3_LO 0x42
#define MIKEY_ATT_4_LO 0x43
#define MIKEY_PAN_LO 0x44
#define MIKEY_STEREO_LO 0x50

// registers which simply latch a value, so writing the same value again
// does nothing and the write can be dropped.
// LFSR (+3), OUTPUT (+2), COUNTER (+6) and OTHER (+7) are changed by the
// hardware itself, so writes to them are always kept.
static bool lynxRegIsLatch(int addr) {
  if (addr>=MIKEY_CHAN_1_LO && addr<MIKEY_ATT_1_LO) {
    switch (addr&7) {
      case MIKEY_VOLUME:
      case MIKEY_FEEDBACK:
      case MIKEY_RELOAD:
      case MIKEY_CONTROL:
        return true;
      default:
        return false;
    }
  }
  if (addr>=MIKEY_ATT_1_LO && addr<=MIKEY_PAN_LO) return true;
  if (addr==MIKEY_STEREO_LO) return true;
  return false;
}

// registers that belong to all channels at once
static bool lynxRegIsGlobal(int addr) {
  return addr==MIKEY_PAN_LO || addr==MIKEY_STEREO_LO;
}

static bool lynxValidLabel(const String& str) {
  if (str.empty()) return false;
  for (size_t i=0; i<str.size(); i++) {
    unsigned char c=(unsigned char)str[i];
    bool alpha=(c>='A' && c<='Z') || (c>='a' && c<='z') || c=='_';
    bool digit=(c>='0' && c<='9');
    if (i==0 && !alpha) return false;
    if (!alpha && !digit) return false;
  }
  return true;
}

// register index used in the channel streams
//   0-7: $FD20+ch*8+index (volume, feedback, output, LFSR, backup, control,
//        counter, other)
//   8:   $FD40+ch (attenuation/pan)
//   9:   $FD44 (attenuation enable)
//   10:  $FD50 (stereo disable)
// for 9 and 10, ch is -1 (they go to the first exported channel).
static void lynxRegToIndex(int addr, int& ch, int& index) {
  if (addr>=MIKEY_CHAN_1_LO && addr<MIKEY_ATT_1_LO) {
    ch=(addr-MIKEY_CHAN_1_LO)>>3;
    index=addr&7;
  } else if (addr>=MIKEY_ATT_1_LO && addr<MIKEY_PAN_LO) {
    ch=addr-MIKEY_ATT_1_LO;
    index=8;
  } else if (addr==MIKEY_PAN_LO) {
    ch=-1;
    index=9; // panning
  } else {
    ch=-1;
    index=10; // stereo
  }
}

static const char* lynxRegNames[11]={
  "VOL", "FB", "OUT", "LFSR", "BAK", "CTL", "CNT", "OTH", "ATT", "PAN", "STE"
};

static const char* lynxLoadRowNarrow=
  "  ldy %1$s_row\n"
  "  lda (%1$s_ptr),y\n"
  "  cmp #$FF\n"
  "  beq %1$s_order ; end of pattern\n"
  "  tay\n"
  "  lda SEQ_TABLE_START_LO,y\n"
  "  sta %1$s_seqlo,x\n"
  "  lda SEQ_TABLE_START_HI,y\n"
  "  sta %1$s_seqhi,x\n";

static const char* lynxLoadRowWide=
  "  lda %1$s_row\n"
  "  asl\n"
  "  tay\n"
  "  lda (%1$s_ptr),y\n"
  "  sta %1$s_seqlo,x\n"
  "  iny\n"
  "  lda (%1$s_ptr),y\n"
  "  beq %1$s_order ; end of pattern\n"
  "  sta %1$s_seqhi,x\n";

// %1$s: label, %2$d: tick rate, %3$d: last song number, %4$s: row loading
// code, %5$s: silence code, %6$s: "all channels done" code,
// %7$s: hardware channel list, %8$s: mask of the bits in $FD44/$FD50 that
// belong to channels not used by the music
static const char* lynxPlayerTemplate=
  "; -------------------------------------------------------------\n"
  "; player (65SC02, ca65 syntax, cc65 calling convention)\n"
  "; -------------------------------------------------------------\n"
  ".zeropage\n"
  "%1$s_ptr:   .res 2 ; scratch pointer\n"
  "%1$s_optr:  .res 2 ; current position in the order list\n"
  "\n"
  ".bss\n"
  "%1$s_sbase: .res 2 ; start of the current song's order list\n"
  "%1$s_patlo: .res NUM_CHANNELS ; current pattern, per channel\n"
  "%1$s_pathi: .res NUM_CHANNELS\n"
  "%1$s_seqlo: .res NUM_CHANNELS ; position in the current sequence\n"
  "%1$s_seqhi: .res NUM_CHANNELS\n"
  "%1$s_wait:  .res NUM_CHANNELS ; idle ticks left\n"
  "%1$s_done:  .res NUM_CHANNELS ; sequence finished\n"
  "%1$s_row:   .res 1 ; row index in the current patterns\n"
  "%1$s_ch:    .res 1 ; channel being played (0 to NUM_CHANNELS-1)\n"
  "%1$s_cb:    .res 1 ; $20+hardware channel*8\n"
  "%1$s_on:    .res 1\n"
  "; copies of $FD44 and $FD50. the player only changes the bits of its own\n"
  "; channels; sound effect code should do the same through these.\n"
  "_%1$s_pan:    .res 1\n"
  "_%1$s_stereo: .res 1\n"
  "\n"
  ".code\n"
  "\n"
  "; void %1$s_init(void);\n"
  "; stops playback and silences the music channels\n"
  "_%1$s_init:\n"
  "  lda #$FF\n"
  "  sta _%1$s_pan\n"
  "  stz _%1$s_stereo\n"
  "; void %1$s_stop(void);\n"
  "_%1$s_stop:\n"
  "  stz %1$s_on\n"
  "%1$s_silence:\n"
  "%5$s"
  "  rts\n"
  "\n"
  "; void __fastcall__ %1$s_play(unsigned char song);\n"
  "; A = song number (0 to %3$d)\n"
  "_%1$s_play:\n"
  "  tay\n"
  "  lda SONG_TABLE_START_LO,y\n"
  "  sta %1$s_optr\n"
  "  sta %1$s_sbase\n"
  "  lda SONG_TABLE_START_HI,y\n"
  "  sta %1$s_optr+1\n"
  "  sta %1$s_sbase+1\n"
  "  lda #1\n"
  "  sta %1$s_on\n"
  "  jmp %1$s_order\n"
  "\n"
  "; unsigned char %1$s_playing(void);\n"
  "_%1$s_playing:\n"
  "  lda %1$s_on\n"
  "  ldx #0\n"
  "  rts\n"
  "\n"
  "; load the order list entry at optr: one pattern per channel\n"
  "%1$s_order:\n"
  "  ldy #0\n"
  "  lda (%1$s_optr),y\n"
  "  cmp #$FE\n"
  "  bcc @load\n"
  "  beq @stop\n"
  "  ; $FF lo hi: loop to song + hi:lo\n"
  "  iny\n"
  "  lda (%1$s_optr),y\n"
  "  clc\n"
  "  adc %1$s_sbase\n"
  "  tax\n"
  "  iny\n"
  "  lda (%1$s_optr),y\n"
  "  adc %1$s_sbase+1\n"
  "  sta %1$s_optr+1\n"
  "  stx %1$s_optr\n"
  "  bra %1$s_order\n"
  "@stop:\n"
  "  ; $FE: end of song\n"
  "  stz %1$s_on\n"
  "  jmp %1$s_silence\n"
  "@load:\n"
  "  ldx #0\n"
  "@pat:\n"
  "  lda (%1$s_optr),y\n"
  "  phy\n"
  "  tay\n"
  "  lda PAT_TABLE_START_LO,y\n"
  "  sta %1$s_patlo,x\n"
  "  lda PAT_TABLE_START_HI,y\n"
  "  sta %1$s_pathi,x\n"
  "  ply\n"
  "  iny\n"
  "  inx\n"
  "  cpx #NUM_CHANNELS\n"
  "  bne @pat\n"
  "  tya\n"
  "  clc\n"
  "  adc %1$s_optr\n"
  "  sta %1$s_optr\n"
  "  bcc :+\n"
  "  inc %1$s_optr+1\n"
  ":\n"
  "  stz %1$s_row\n"
  "  ; fall through\n"
  "\n"
  "; load the sequences of the current row, or go to the next order\n"
  "; when the patterns have ended\n"
  "%1$s_loadrow:\n"
  "  ldx #0\n"
  "@ch:\n"
  "  lda %1$s_patlo,x\n"
  "  sta %1$s_ptr\n"
  "  lda %1$s_pathi,x\n"
  "  sta %1$s_ptr+1\n"
  "%4$s"
  "  stz %1$s_wait,x\n"
  "  stz %1$s_done,x\n"
  "  inx\n"
  "  cpx #NUM_CHANNELS\n"
  "  bne @ch\n"
  "  rts\n"
  "\n"
  "; void %1$s_update(void);\n"
  "; call once per tick (%2$d Hz), e.g. from the VBL or a timer IRQ.\n"
  "; uses A, X, Y.\n"
  "_%1$s_update:\n"
  "  lda %1$s_on\n"
  "  bne @tick\n"
  "  rts\n"
  "@tick:\n"
  "  stz %1$s_ch\n"
  "@chan:\n"
  "  ldx %1$s_ch\n"
  "  lda %1$s_done,x\n"
  "  bne @next\n"
  "  lda %1$s_wait,x\n"
  "  beq @read\n"
  "  dec %1$s_wait,x\n"
  "  bra @next\n"
  "@read:\n"
  "  lda %1$s_seqlo,x\n"
  "  sta %1$s_ptr\n"
  "  lda %1$s_seqhi,x\n"
  "  sta %1$s_ptr+1\n"
  "  lda %1$s_hwch,x\n"
  "  asl\n"
  "  asl\n"
  "  asl\n"
  "  ora #$20\n"
  "  sta %1$s_cb\n"
  "  ldy #0\n"
  "@loop:\n"
  "  lda (%1$s_ptr),y\n"
  "  bmi @cmd\n"
  "  iny\n"
  "  cmp #8\n"
  "  bcs @ext\n"
  "  ora %1$s_cb ; channel register\n"
  "  tax\n"
  "@write:\n"
  "  lda (%1$s_ptr),y\n"
  "  sta $FD00,x\n"
  "  iny\n"
  "  bra @loop\n"
  "@ext:\n"
  "  bne @glob\n"
  "  ldx %1$s_ch ; channel attenuation\n"
  "  lda %1$s_hwch,x\n"
  "  ora #$40\n"
  "  tax\n"
  "  bra @write\n"
  "@cmd:\n"
  "  ldx %1$s_ch\n"
  "  cmp #$FF\n"
  "  beq @end\n"
  "  ; $80-$FC: end of tick, then idle (byte-$80) ticks\n"
  "  and #$7F\n"
  "  sta %1$s_wait,x\n"
  "  iny\n"
  "  tya\n"
  "  clc\n"
  "  adc %1$s_ptr\n"
  "  sta %1$s_seqlo,x\n"
  "  lda %1$s_ptr+1\n"
  "  adc #0\n"
  "  sta %1$s_seqhi,x\n"
  "  bra @next\n"
  "@end:\n"
  "  ; $FF: end of sequence (row finished for this channel)\n"
  "  inc %1$s_done,x\n"
  "@next:\n"
  "  inc %1$s_ch\n"
  "  lda %1$s_ch\n"
  "  cmp #NUM_CHANNELS\n"
  "  beq @rowend\n"
  "  jmp @chan\n"
  "@rowend:\n"
  "  ; all channels finish a row on the same tick\n"
  "%6$s"
  "  beq @out\n"
  "  inc %1$s_row\n"
  "  jsr %1$s_loadrow\n"
  "  lda %1$s_on\n"
  "  beq @out\n"
  "  jmp @tick ; start the new row in this same tick\n"
  "@out:\n"
  "  rts\n"
  "@glob:\n"
  "  ; 9: $FD44, 10: $FD50. only the bits of the music channels change\n"
  "  cmp #10\n"
  "  lda #0\n"
  "  rol\n"
  "  tax\n"
  "  lda _%1$s_pan,x\n"
  "  and #%8$s\n"
  "  ora (%1$s_ptr),y\n"
  "  sta _%1$s_pan,x\n"
  "  cpx #0\n"
  "  bne @ste\n"
  "  sta $FD44\n"
  "  bra @gdone\n"
  "@ste:\n"
  "  sta $FD50\n"
  "@gdone:\n"
  "  iny\n"
  "  jmp @loop\n"
  "\n"
  "; hardware channel of each music channel\n"
  "%1$s_hwch:\n"
  "  .byte %7$s\n"
  "\n";

// one row of a song as played: per hardware channel, the encoded sequence
struct LynxRow {
  int order, row, ticks;
  std::vector<unsigned char> seq[4];
  LynxRow(int o, int r): order(o), row(r), ticks(0) {}
};

struct LynxSong {
  String name;
  std::vector<LynxRow> rows;
  int loopRow;
  size_t ticks;
  LynxSong(): loopRow(-1), ticks(0) {}
};

// turn a sequence into a readable comment, one tick per line
static String lynxDescribeTick(const std::vector<unsigned char>& tickData, size_t from, size_t to) {
  String ret;
  for (size_t i=from; i<to; i++) {
    unsigned char b=tickData[i];
    if (b<0x80 && i+1<to) {
      if (!ret.empty()) ret+=" ";
      ret+=fmt::sprintf("%s=$%.2X",(b<=10)?lynxRegNames[b]:"?",tickData[i+1]);
      i++;
    } else if (b>=0x80 && b<0xfd) {
      if (!ret.empty()) ret+=" ";
      ret+=fmt::sprintf("D%d",(b&0x7f)+1);
    }
  }
  return ret;
}

void DivExportLynx::run() {
  int tickRate=conf.getInt("tickRate",0);
  bool loop=conf.getBool("loop",true);
  bool allSongs=conf.getBool("allSubSongs",true);
  int format=conf.getInt("format",0);
  String label=conf.getString("baseLabel","lynxmus");
  int sysToExport=conf.getInt("sysToExport",-1);
  int channelMask=conf.getInt("channels",15)&15;

  if (!lynxValidLabel(label)) {
    logAppendf("WARNING: invalid label \"%s\", using \"lynxmus\"",label);
    label="lynxmus";
  }

  // channels to export
  std::vector<int> selectedChan;
  for (int ch=0; ch<4; ch++) {
    if (channelMask&(1<<ch)) selectedChan.push_back(ch);
  }
  if (selectedChan.empty()) {
    logAppend("ERROR: no channels selected for export");
    failed=true;
    running=false;
    return;
  }
  int numCh=(int)selectedChan.size();
  bool chExported[4];
  // bits of the exported channels in $FD44 and $FD50
  int musicBits=0;
  for (int ch=0; ch<4; ch++) {
    chExported[ch]=(channelMask&(1<<ch))!=0;
    if (chExported[ch]) musicBits|=(1<<ch)|(1<<(ch+4));
  }
  if (numCh<4) {
    String list;
    for (int ch=0; ch<4; ch++) {
      if (chExported[ch]) continue;
      if (!list.empty()) list+=", ";
      list+=fmt::sprintf("%d",ch+1);
    }
    logAppendf("channel%s %s left free for sound effects",(numCh==3)?"":"s",list);
  }

  // locate the Lynx chip
  int LYNX=-1;
  int ignored=0;
  for (int i=0; i<e->song.systemLen; i++) {
    if (e->song.system[i]==DIV_SYSTEM_LYNX) {
      if (LYNX<0 && (sysToExport<0 || sysToExport==i)) {
        LYNX=i;
        logAppendf("Lynx detected as chip id %d",i);
        continue;
      }
    }
    ignored++;
    logAppendf("ignoring chip id %d (%s)",i,e->getSystemName(e->song.system[i]));
  }
  if (LYNX<0) {
    logAppend("ERROR: could not find an Atari Lynx chip");
    failed=true;
    running=false;
    return;
  }
  if (ignored>0) {
    logAppendf("WARNING: %d chip%s will not be exported",ignored,(ignored>1)?"s":"");
  }
  if (e->song.sampleLen>0) {
    logAppend("WARNING: PCM sample playback is not supported by this export and will be silent");
  }

  size_t origSubSong=e->getCurrentSubSong();
  std::vector<size_t> subSongs;
  if (allSongs) {
    for (size_t i=0; i<e->song.subsong.size(); i++) subSongs.push_back(i);
  } else {
    subSongs.push_back(origSubSong);
  }
  if (subSongs.size()>255) {
    logAppend("ERROR: too many subsongs (max 255)");
    failed=true;
    running=false;
    return;
  }

  int songRate=tickRate;
  if (songRate<=0) {
    songRate=(int)(e->song.subsong[subSongs[0]]->hz+0.5f);
    if (songRate<=0) songRate=60;
  }

  std::vector<LynxSong> songs;
#if 0
  bool warnedAddr=false;
  bool warnedChannel[4]={false,false,false,false};
#endif

  e->stop();
  e->repeatPattern=false;

  logAppend("playing and logging register writes...");

  e->synchronizedSoft([&]() {
    double origRate=e->got.rate;

    for (size_t i=0; i<subSongs.size() && !mustAbort; i++) {
      e->changeSong(subSongs[i]);
      LynxSong song;
      song.name=e->curSubSong->name;

      int rate=tickRate;
      if (rate<=0) rate=(int)(e->curSubSong->hz+0.5f);
      if (rate<=0) rate=60;
      if (rate!=songRate) {
        logAppendf("WARNING: subsong %d runs at %d Hz but the player is called at %d Hz; exporting it at %d Hz",(int)i,rate,songRate,songRate);
      }
      e->got.rate=songRate;

      e->calcSongTimestamps();
      int loopOrder=e->curSubSong->ts.loopStart.order;
      int loopRow=e->curSubSong->ts.loopStart.row;
      logAppendf("subsong %d: loop point: %d %d",(int)i,loopOrder,loopRow);
      e->warnings="";

      e->curOrder=0;
      e->freelance=false;
      e->playing=false;
      e->extValuePresent=false;
      e->remainingLoops=-1;

      // per channel state while encoding
      std::vector<unsigned char> curWrites[4];
      int curTicks[4]={0,0,0,0};
      int shadow[256];
      memset(shadow,-1,256*sizeof(int));
      bool snapshotPending=false;
      bool loopMarked=false;
      std::vector<DivRegWrite> pending;

      auto closeToken=[&](int ch) {
        if (curTicks[ch]<=0) return;
        std::vector<unsigned char>& seq=song.rows.back().seq[ch];
        seq.insert(seq.end(),curWrites[ch].begin(),curWrites[ch].end());
        seq.push_back(0x80+curTicks[ch]-1);
        curWrites[ch].clear();
        curTicks[ch]=0;
      };

      auto startRow=[&](int order, int row) {
        if (!song.rows.empty()) {
          if (song.rows.back().ticks==0) {
            // a row without any ticks: let the next one take its place
            song.rows.back().order=order;
            song.rows.back().row=row;
            return;
          }
          for (int ch=0; ch<4; ch++) closeToken(ch);
        }
        song.rows.push_back(LynxRow(order,row));
      };

      // collapse writes to the last value per register, drop writes to
      // channels that are not exported and redundant latch writes, then
      // add one tick to every channel of the current row.
      auto emitTick=[&](const std::vector<DivRegWrite>& writes) {
        std::vector<DivRegWrite> tick;
        for (const DivRegWrite& w: writes) {
          int a=w.addr&0xff;
          int v=w.val&0xff;
#if 0
          if (a<LYNX_REG_FIRST || a>LYNX_REG_LAST || (a>0x44 && a<0x50)) {
            if (!warnedAddr) {
              logAppendf("WARNING: ignoring write to unexpected register $%.2x",a);
              warnedAddr=true;
            }
            continue;
          }
#endif
          if (lynxRegIsGlobal(a)) {
            v&=musicBits;
#if 0
          } else {
            int ch, index;
            lynxRegToIndex(a,ch,index);
            if (!chExported[ch]) {
              if (index==0 && v!=0 && !warnedChannel[ch]) {
                logAppendf("WARNING: channel %d plays sound, but it is not exported",ch+1);
                warnedChannel[ch]=true;
              }
              continue;
            }
#endif
          }
          for (size_t j=0; j<tick.size(); j++) {
            if ((int)(tick[j].addr&0xff)==a) {
              tick.erase(tick.begin()+j);
              break;
            }
          }
          tick.push_back(DivRegWrite(a,v));
        }

        std::vector<unsigned char> chWrites[4];
        auto put=[&](int addr, int val) {
          int ch, index;
          lynxRegToIndex(addr,ch,index);
          if (ch<0) ch=selectedChan[0];
          chWrites[ch].push_back(index);
          chWrites[ch].push_back(val);
        };

        if (snapshotPending) {
          // restore the full latch state at the loop point, so that
          // jumping back from the end sounds the same as the first pass.
          for (int addr=LYNX_REG_FIRST; addr<=LYNX_REG_LAST; addr++) {
            if (!lynxRegIsLatch(addr) || shadow[addr]<0) continue;
            bool overridden=false;
            for (const DivRegWrite& w: tick) {
              if ((int)w.addr==addr) {
                overridden=true;
                break;
              }
            }
            if (!overridden) put(addr,shadow[addr]);
          }
        }

        for (const DivRegWrite& w: tick) {
          int addr=w.addr;
          int val=w.val;
          if (!snapshotPending && lynxRegIsLatch(addr) && shadow[addr]==val) continue;
          put(addr,val);
          shadow[addr]=val;
        }
        snapshotPending=false;

        for (int ch=0; ch<4; ch++) {
          if (!chWrites[ch].empty() || curTicks[ch]==0 || curTicks[ch]>=LYNX_MAX_WAIT) {
            closeToken(ch);
            curWrites[ch]=chWrites[ch];
            curTicks[ch]=1;
          } else {
            curTicks[ch]++;
          }
        }
        song.rows.back().ticks++;
        song.ticks++;
      };

      e->playSub(false);
      DivDispatch* dispatch=e->disCont[LYNX].dispatch;
      dispatch->toggleRegisterDump(true);

      // put the music channels in a known state at the start of the song
      for (int ch=0; ch<4; ch++) {
        pending.push_back(DivRegWrite(0x20+(ch<<3),0)); // volume
        pending.push_back(DivRegWrite(0x25+(ch<<3),0)); // control (timer off)
        pending.push_back(DivRegWrite(0x40+ch,0xff)); // full attenuation level
      }
      pending.push_back(DivRegWrite(0x44,0xff));
      pending.push_back(DivRegWrite(0x50,0x00));
      std::vector<DivRegWrite>& first=dispatch->getRegisterWrites();
      pending.insert(pending.end(),first.begin(),first.end());
      first.clear();

      while (!mustAbort) {
        int ticksBefore=e->ticks;
        if (e->nextTick(false,true) || !e->playing) {
          dispatch->getRegisterWrites().clear();
          break;
        }
        // nextRow() resets the tick counter, so it only goes up (or stays
        // the same at speed 1) when a new row begins
        if (song.rows.empty() || e->ticks>=ticksBefore) {
          startRow(e->prevOrder,e->prevRow);
          if (loop && !loopMarked && e->prevOrder==loopOrder && e->prevRow==loopRow) {
            song.loopRow=(int)song.rows.size()-1;
            snapshotPending=true;
            loopMarked=true;
          }
        }
        std::vector<DivRegWrite>& writes=dispatch->getRegisterWrites();
        pending.insert(pending.end(),writes.begin(),writes.end());
        writes.clear();

        for (int k=0; k<e->cycles; k++) {
          emitTick(pending);
          pending.clear();
        }
      }

      if (!song.rows.empty()) {
        if (!pending.empty() || song.rows.back().ticks==0) emitTick(pending);
        for (int ch=0; ch<4; ch++) closeToken(ch);
      }

      dispatch->toggleRegisterDump(false);
      e->remainingLoops=-1;
      e->playing=false;
      e->freelance=false;
      e->extValuePresent=false;

      if (loop && (song.loopRow<0 || song.loopRow>=(int)song.rows.size())) {
        logAppendf("WARNING: subsong %d: no usable loop point found; it will end instead",(int)i);
        song.loopRow=-1;
      }
      if (!loop) song.loopRow=-1;
      logAppendf("subsong %d: %d rows, %d ticks",(int)i,(int)song.rows.size(),(int)song.ticks);
      songs.push_back(song);
      progress[0].amount=0.8f*(float)(i+1)/(float)subSongs.size();
    }

    e->got.rate=origRate;
    e->changeSong(origSubSong);
  });

  if (mustAbort) {
    logAppend("aborted!");
    failed=true;
    running=false;
    return;
  }

  // build the tables.
  // sequences: one row of one channel, deduplicated.
  // patterns: the list of sequences of a channel over a run of rows,
  //           deduplicated (channels share them, as register numbers in
  //           sequences are relative to the channel).
  // order lists: per song, one pattern per exported channel per entry.
  std::map<std::vector<unsigned char>,int> seqIds;
  std::vector<std::vector<unsigned char>> seqData;
  std::vector<String> seqNames;
  std::map<std::vector<int>,int> patIds;
  std::vector<std::vector<int>> patData;
  std::vector<String> patNames;
  std::vector<std::vector<std::vector<int>>> orderLists;
  std::vector<int> loopEntries;
  std::set<String> usedNames;
  auto uniqueName=[&](const String& name) {
    String ret=name;
    int n=2;
    while (usedNames.count(ret)) ret=fmt::sprintf("%s_%d",name,n++);
    usedNames.insert(ret);
    return ret;
  };

  // first pass: sequences (per row, per exported channel)
  std::vector<std::vector<std::vector<int>>> rowSeq(songs.size());
  for (size_t i=0; i<songs.size(); i++) {
    LynxSong& song=songs[i];
    for (size_t j=0; j<song.rows.size(); j++) {
      std::vector<int> ids;
      for (int k=0; k<numCh; k++) {
        int ch=selectedChan[k];
        std::vector<unsigned char> seq=song.rows[j].seq[ch];
        seq.push_back(0xff);
        std::map<std::vector<unsigned char>,int>::iterator it=seqIds.find(seq);
        if (it==seqIds.end()) {
          int id=(int)seqData.size();
          seqIds[seq]=id;
          seqData.push_back(seq);
          seqNames.push_back(uniqueName(fmt::sprintf("SEQ_S%.2X_O%.2X_R%.2X_C%.2X",(int)i,song.rows[j].order,song.rows[j].row,ch)));
          ids.push_back(id);
        } else {
          ids.push_back(it->second);
        }
      }
      rowSeq[i].push_back(ids);
    }
  }

  // with more than 255 sequences, patterns hold sequence addresses (2 bytes
  // per row) instead of indices into the sequence table.
  bool wide=(seqData.size()>255);
  size_t maxRows=wide?LYNX_MAX_PATTERN_ROWS_WIDE:LYNX_MAX_PATTERN_ROWS;
  if (wide) {
    logAppendf("%d sequences: using 2-byte sequence addresses in patterns",(int)seqData.size());
  }

  // second pass: patterns and order lists
  for (size_t si=0; si<songs.size(); si++) {
    LynxSong& song=songs[si];
    std::vector<std::vector<int>> orders;
    int loopEntry=-1;

    // split the rows into entries: runs of consecutive rows in one order
    size_t r=0;
    while (r<song.rows.size()) {
      size_t start=r;
      r++;
      while (r<song.rows.size() &&
             (int)r!=song.loopRow &&
             song.rows[r].order==song.rows[r-1].order &&
             song.rows[r].row==song.rows[r-1].row+1 &&
             r-start<maxRows) {
        r++;
      }
      if ((int)start==song.loopRow) loopEntry=(int)orders.size();

      std::vector<int> entry;
      for (int i=0; i<numCh; i++) {
        std::vector<int> pat;
        for (size_t k=start; k<r; k++) pat.push_back(rowSeq[si][k][i]);
        std::map<std::vector<int>,int>::iterator it=patIds.find(pat);
        if (it==patIds.end()) {
          int id=(int)patData.size();
          patIds[pat]=id;
          patData.push_back(pat);
          patNames.push_back(uniqueName(fmt::sprintf("PAT_S%.2X_C%.2X_O%.2X_R%.2X",(int)si,selectedChan[i],song.rows[start].order,song.rows[start].row)));
          entry.push_back(id);
        } else {
          entry.push_back(it->second);
        }
      }
      orders.push_back(entry);
    }
    orderLists.push_back(orders);
    loopEntries.push_back(loopEntry);
  }

  logAppendf("%d sequences, %d patterns",(int)seqData.size(),(int)patData.size());
  if (seqData.size()>65535) {
    logAppend("ERROR: too many sequences");
    failed=true;
    running=false;
    return;
  }
  if (patData.size()>254) {
    logAppendf("ERROR: the song has %d different patterns, but at most 254 are supported. try exporting fewer subsongs.",(int)patData.size());
    failed=true;
    running=false;
    return;
  }

  // sizes
  size_t songTableSize=songs.size()*2;
  size_t songDataSize=0;
  for (size_t si=0; si<orderLists.size(); si++) {
    songDataSize+=orderLists[si].size()*numCh+((loopEntries[si]>=0)?3:1);
  }
  size_t patTableSize=patData.size()*2;
  size_t patDataSize=0;
  for (size_t i=0; i<patData.size(); i++) {
    patDataSize+=wide?(patData[i].size()*2+2):(patData[i].size()+1);
  }
  size_t seqTableSize=wide?0:seqData.size()*2;
  size_t seqDataSize=0;
  for (size_t i=0; i<seqData.size(); i++) {
    seqDataSize+=seqData[i].size();
  }
  size_t totalSize=songTableSize+songDataSize+patTableSize+patDataSize+seqTableSize+seqDataSize;
  logAppendf("total data size: %d bytes",(int)totalSize);
  if (totalSize>32768) {
    logAppendf("WARNING: song data is %d bytes; this is a lot of the Lynx's 64K RAM",(int)totalSize);
  }

  logAppend("writing data...");
  progress[0].amount=0.95f;

  SafeWriter* w=new SafeWriter;
  w->init();

  // channel lists for the comments and the player
  String chList, hwList;
  for (int i=0; i<numCh; i++) {
    if (i>0) {
      chList+=", ";
      hwList+=",";
    }
    chList+=fmt::sprintf("%d",selectedChan[i]+1);
    hwList+=fmt::sprintf("%d",selectedChan[i]);
  }

  bool withPlayer=(format==0);
  w->writeText("; Atari Lynx (Mikey) music exported by Furnace\n");
  w->writeText(fmt::sprintf("; Song: %s\n; Author: %s\n",e->song.name,e->song.author));
  w->writeText(fmt::sprintf("; tick rate: %d Hz\n",songRate));
  if (numCh<4) {
    w->writeText(fmt::sprintf("; music channels: %s (the others are left free for sound effects)\n",chList));
  }
  w->writeText(";\n");
  w->writeText("; usage from C (cc65):\n");
  if (withPlayer) {
    w->writeText(fmt::sprintf(";   void %s_init(void);\n",label));
    w->writeText(fmt::sprintf(";   void __fastcall__ %s_play(unsigned char song);\n",label));
    w->writeText(fmt::sprintf(";   void %s_update(void);   /* call %d times per second */\n",label,songRate));
    w->writeText(fmt::sprintf(";   void %s_stop(void);\n",label));
    w->writeText(fmt::sprintf(";   unsigned char %s_playing(void);\n",label));
    w->writeText(fmt::sprintf(";   extern unsigned char %s_pan, %s_stereo; /* copies of $FD44 and $FD50 */\n",label,label));
    w->writeText(";\n");
    w->writeText(fmt::sprintf(";   %s_init();\n;   %s_play(0);\n",label,label));
  } else {
    w->writeText(";   the tables below are exported for use by your own player\n");
  }
  w->writeText(";\n");
  w->writeText("; data layout:\n");
  w->writeText(";   SONG_TABLE   -> order list of each song\n");
  w->writeText(";   order list   -> NUM_CHANNELS pattern numbers per entry,\n");
  w->writeText(";                   then $FF lo hi (loop to song + hi:lo) or $FE (end)\n");
  if (wide) {
    w->writeText(";   PAT_TABLE    -> pattern: one sequence address per row, then .word 0\n");
    w->writeText(";   sequence     -> what one channel does during one row:\n");
  } else {
    w->writeText(";   PAT_TABLE    -> pattern: one sequence number per row, then $FF\n");
    w->writeText(";   SEQ_TABLE    -> sequence: what one channel does during one row:\n");
  }
  w->writeText(";     $00-$0A vv   write vv to a register (relative to the channel):\n");
  w->writeText(";                  0 VOL, 1 FB, 2 OUT, 3 LFSR, 4 BAK, 5 CTL, 6 CNT,\n");
  w->writeText(";                  7 OTH ($FD20+ch*8+n), 8 ATT ($FD40+ch),\n");
  w->writeText(";                  9 PAN ($FD44), 10 STE ($FD50) (music channel bits only)\n");
  w->writeText(";     $80-$FC      end of tick, then idle (byte-$80) more ticks\n");
  w->writeText(";     $FF          end of sequence\n");
  w->writeText(";   comments show each tick as REG=value ... Dn (n = ticks)\n\n");
  w->writeText(".setcpu \"65SC02\"\n\n");
  if (withPlayer) {
    w->writeText(fmt::sprintf(".export _%1$s_init, _%1$s_play, _%1$s_update, _%1$s_stop, _%1$s_playing\n",label));
    w->writeText(fmt::sprintf(".export _%1$s_pan, _%1$s_stereo\n",label));
  } else {
    w->writeText(".export SONG_TABLE_START_LO, SONG_TABLE_START_HI\n");
    w->writeText(".export PAT_TABLE_START_LO, PAT_TABLE_START_HI\n");
    if (!wide) w->writeText(".export SEQ_TABLE_START_LO, SEQ_TABLE_START_HI\n");
  }
  w->writeText(fmt::sprintf("\nNUM_SONGS = %d\n",(int)songs.size()));
  w->writeText(fmt::sprintf("NUM_CHANNELS = %d ; music channels: %s\n",numCh,chList));
  w->writeText(fmt::sprintf("NUM_PATTERNS = %d\n",(int)patData.size()));
  w->writeText(fmt::sprintf("NUM_SEQUENCES = %d\n",(int)seqData.size()));
  w->writeText(fmt::sprintf("SEQ_WIDE = %d ; 1: patterns hold sequence addresses (.word) instead of indices\n\n",wide?1:0));

  if (withPlayer) {
    String loadRow=fmt::sprintf(wide?lynxLoadRowWide:lynxLoadRowNarrow,label);
    String silence;
    for (int i=0; i<numCh; i++) {
      silence+=fmt::sprintf("  stz $FD%.2X ; volume 0 (channel %d)\n",0x20+(selectedChan[i]<<3),selectedChan[i]+1);
    }
    String allDone=fmt::sprintf("  lda %s_done\n",label);
    for (int i=1; i<numCh; i++) {
      allDone+=fmt::sprintf("  and %s_done+%d\n",label,i);
    }
    String keepMask=fmt::sprintf("$%.2X",(~musicBits)&0xff);
    w->writeText(fmt::sprintf(lynxPlayerTemplate,label,songRate,(int)songs.size()-1,loadRow,silence,allDone,hwList,keepMask));
  }

  w->writeText(".rodata\n\n");

  // song table
  w->writeText("; Song Lookup Table\n");
  w->writeText("SONG_TABLE_START_LO:\n");
  for (size_t si=0; si<songs.size(); si++) {
    w->writeText(fmt::sprintf("    .byte <SONG_%d_ADDR\n",(int)si));
  }
  w->writeText("SONG_TABLE_START_HI:\n");
  for (size_t si=0; si<songs.size(); si++) {
    w->writeText(fmt::sprintf("    .byte >SONG_%d_ADDR\n",(int)si));
  }

  // order lists
  w->writeText("; songs\n");
  for (size_t si=0; si<songs.size(); si++) {
    if (songs[si].name.empty()) {
      w->writeText(fmt::sprintf("SONG_%d_ADDR: ; %d ticks\n",(int)si,(int)songs[si].ticks));
    } else {
      w->writeText(fmt::sprintf("SONG_%d_ADDR: ; %s, %d ticks\n",(int)si,songs[si].name,(int)songs[si].ticks));
    }
    for (size_t k=0; k<orderLists[si].size(); k++) {
      if ((int)k==loopEntries[si]) {
        w->writeText(fmt::sprintf("SONG_%d_LOOP:\n",(int)si));
      }
      std::vector<int>& o=orderLists[si][k];
      String line="    .byte ";
      for (int i=0; i<numCh; i++) {
        if (i>0) line+=", ";
        line+=patNames[o[i]];
      }
      w->writeText(line+"\n");
    }
    if (loopEntries[si]>=0) {
      w->writeText(fmt::sprintf("    .byte $FF\n    .word SONG_%d_LOOP-SONG_%d_ADDR\n",(int)si,(int)si));
    } else {
      w->writeText("    .byte $FE\n");
    }
  }
  w->writeText("\n");

  // pattern table
  w->writeText("; Pattern Lookup Table\n");
  w->writeText("PAT_TABLE_START_LO:\n");
  for (size_t i=0; i<patData.size(); i++) {
    w->writeText(fmt::sprintf("%s = * - PAT_TABLE_START_LO\n   .byte <%s_ADDR\n",patNames[i],patNames[i]));
  }
  w->writeText("PAT_TABLE_START_HI:\n");
  for (size_t i=0; i<patData.size(); i++) {
    w->writeText(fmt::sprintf("   .byte >%s_ADDR\n",patNames[i]));
  }
  for (size_t i=0; i<patData.size(); i++) {
    w->writeText(fmt::sprintf("%s_ADDR:\n",patNames[i]));
    std::vector<int>& p=patData[i];
    if (wide) {
      for (size_t k=0; k<p.size(); k+=4) {
        String line="    .word ";
        for (size_t j=k; j<p.size() && j<k+4; j++) {
          if (j>k) line+=",";
          line+=seqNames[p[j]]+"_ADDR";
        }
        w->writeText(line+"\n");
      }
      w->writeText("    .word 0\n");
    } else {
      for (size_t k=0; k<p.size(); k+=8) {
        String line="    .byte ";
        for (size_t j=k; j<p.size() && j<k+8; j++) {
          if (j>k) line+=",";
          line+=seqNames[p[j]];
        }
        w->writeText(line+"\n");
      }
      w->writeText("    .byte 255\n");
    }
  }
  w->writeText("\n");

  // sequence table
  if (!wide) {
    w->writeText("; Sequence Lookup Table\n");
    w->writeText("SEQ_TABLE_START_LO:\n");
    for (size_t i=0; i<seqData.size(); i++) {
      w->writeText(fmt::sprintf("%s = * - SEQ_TABLE_START_LO\n   .byte <%s_ADDR\n",seqNames[i],seqNames[i]));
    }
    w->writeText("SEQ_TABLE_START_HI:\n");
    for (size_t i=0; i<seqData.size(); i++) {
      w->writeText(fmt::sprintf("   .byte >%s_ADDR\n",seqNames[i]));
    }
  }
  w->writeText("\n; Sequences\n");
  for (size_t i=0; i<seqData.size(); i++) {
    std::vector<unsigned char>& tickData=seqData[i];
    w->writeText(fmt::sprintf("%s_ADDR:\n",seqNames[i]));
    size_t from=0;
    int total=0;
    for (size_t k=0; k<tickData.size(); k++) {
      if (tickData[k]<0x80) {
        k++;
        continue;
      }
      if (tickData[k]==0xff) break;
      total+=(tickData[k]&0x7f)+1;
      w->writeText("    ; "+lynxDescribeTick(tickData,from,k+1)+"\n");
      String line="    .byte ";
      for (size_t j=from; j<=k; j++) {
        if (j>from) line+=",";
        line+=fmt::sprintf("$%.2X",tickData[j]);
      }
      w->writeText(line+"\n");
      from=k+1;
    }
    w->writeText(fmt::sprintf("    .byte $FF\n    ; total duration: %d\n",total));
  }

  w->writeText(fmt::sprintf("\n; Song Table Size %d\n",(int)songTableSize));
  w->writeText(fmt::sprintf("; Song Data Size %d\n",(int)songDataSize));
  w->writeText(fmt::sprintf("; Pattern Lookup Table Size %d\n",(int)patTableSize));
  w->writeText(fmt::sprintf("; Pattern Data Size %d\n",(int)patDataSize));
  w->writeText(fmt::sprintf("; Sequence Lookup Table Size %d\n",(int)seqTableSize));
  w->writeText(fmt::sprintf("; Sequence Data Size %d\n",(int)seqDataSize));
  w->writeText(fmt::sprintf("; Total Data Size %d\n",(int)totalSize));

  output.push_back(DivROMExportOutput("export.s",w));

  progress[0].amount=1.0f;
  logAppend("finished!");
  running=false;
}

bool DivExportLynx::go(DivEngine* eng) {
  progress[0].name="Progress";
  progress[0].amount=0.0f;

  e=eng;
  running=true;
  failed=false;
  mustAbort=false;
  exportThread=new std::thread(&DivExportLynx::run,this);
  return true;
}

void DivExportLynx::wait() {
  if (exportThread!=NULL) {
    logV("waiting for export thread...");
    exportThread->join();
    delete exportThread;
    exportThread=NULL;
  }
}

void DivExportLynx::abort() {
  mustAbort=true;
  wait();
}

bool DivExportLynx::isRunning() {
  return running;
}

bool DivExportLynx::hasFailed() {
  return failed;
}

DivROMExportProgress DivExportLynx::getProgress(int index) {
  if (index<0 || index>1) return progress[1];
  return progress[index];
}
