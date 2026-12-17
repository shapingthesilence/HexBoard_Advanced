#pragma once
#include "preview.h"
#include "browser.h"
namespace UserSettings { struct Geometry; }
namespace ContentLibrary {
constexpr unsigned kBundles=256,kRecords=255,kBundleBytes=262144,kObjectBytes=16384;
struct Record { uint32_t offset=0,length=0;uint16_t handle=0;uint8_t type=0,id[16]={};char name[20]={},folder[20]={}; };
struct Plan { Record records[5];unsigned count=0;uint16_t tuning=0,layout=0,scale=0,key=0xffff;bool lock=false;uint8_t colorMode=0xff; };
// Core 0 only. Raw HGB v3/HBS1 bytes are retained for lossless web read/export.
void begin(uint8_t* scratch);
bool writable();
bool readOnly(uint16_t handle);
unsigned count(uint8_t type,int tuning=-1,int layout=-1,const char* folder="",unsigned slotLimit=kBundles);
bool item(uint8_t type,unsigned ordinal,Record& out,int tuning=-1,int layout=-1,const char* folder="",unsigned slotLimit=kBundles);
bool lookup(uint8_t type,uint16_t handle,Record& out);
unsigned read(const Record& record,unsigned offset,uint8_t* bytes,unsigned length);
bool beginWrite(unsigned bytes);
bool append(const uint8_t* bytes,unsigned length);
bool commit(uint8_t* tuningId=nullptr); // tuningId: the saved tuning's.
void abort();
bool erase(uint16_t tuningHandle);
bool saveOrder(const uint8_t* bytes,unsigned length);
bool plan(uint8_t category,unsigned ordinal,const uint8_t* tuningId,const uint8_t* layoutId,const uint8_t* scaleId,Plan& out);
void selected(const Plan& plan);
void adopt(const uint8_t* tuningId);
const Record* selectedItem(uint8_t type,unsigned ordinal);
unsigned selectedCount(uint8_t type);
unsigned selectedIndex(uint8_t type,const uint8_t* id);
unsigned tuningIndex(const uint8_t* id);
bool saveSelection(const uint8_t* tuningId,const uint8_t* layoutId,const uint8_t* scaleId,unsigned key=0xffff,bool lock=false,unsigned colorMode=0xff);
bool selectable(const uint8_t* tuningId,const uint8_t* layoutId,const uint8_t* scaleId);
UserSettings::Geometry startupSelection();
bool startup(Plan& out, const UserSettings::Geometry* selection = nullptr);
// Category 1 layout, 2 tuning, 3 scale. folder=-1 lists root items and named folders.
// Requests are memory-only; serviceBrowse performs bounded metadata work.
void browse(unsigned category,int folder=-1,unsigned row=0);
void serviceBrowse();
unsigned browseLoaded();
unsigned browseFirst();
unsigned browseCount();
const char* browseName(unsigned row);
// A layout row's device rotation in quarter turns; -1 until its name is read.
// For a tuning, that of the layout plan() would open with it; visible rows are
// read a few records at a time once the names are in.
int browseTurn(unsigned row);
void browseLayout(const uint8_t* layoutId); // The chosen layout, which a tuning that has it keeps.
bool browseReady();
bool browseFailed();
unsigned browseOrdinal(unsigned row);
unsigned browseRowForOrdinal(unsigned ordinal);
int browseFolder();
unsigned folderCount();
bool browseIsFolder(unsigned row);
int folderForOrdinal(unsigned category,unsigned ordinal);
void invalidateBrowse();
unsigned revision();
// Incremental first-use CRC check before selecting a saved tuning.
int prepare(unsigned category,unsigned ordinal);
void cancelPrepare();
uint32_t maintenanceMaxUs();
}
