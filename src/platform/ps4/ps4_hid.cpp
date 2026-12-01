// SPDX-License-Identifier: GPL-3.0-or-later
// Structure layouts: OrbisKeyboardData as in the OpenOrbis headers, shadPS4 and PS4Recomp (they
// agree on the offsets); OrbisMouseData and OrbisMouseOpenParam as in shadPS4; the IME dialog
// setting as in the OpenOrbis headers, with UTF-16 text buffers.
#include "ps4_hid.hpp"
#include "../../input/input_queue.hpp"
#include <array>
#include <cstdio>
#include <cstring>

extern "C" {
struct Ps4KeyboardData {
    std::uint32_t timestamp; std::uint8_t padding[12]; std::int32_t connected; std::int32_t count;
    std::uint32_t locks, mods; std::uint16_t keycodes[32];
};
struct Ps4MouseData {
    std::uint64_t timestamp; std::uint8_t connected; std::uint32_t buttons; std::int32_t x, y, wheel, tilt; std::uint8_t reserve[8];
};
struct Ps4MouseOpenParam { std::uint8_t behavior; std::uint8_t reserve[7]; };
struct Ps4ImeDialogSetting {
    std::uint32_t userId; std::int32_t type; std::uint64_t supportedLanguages; std::int32_t enterLabel, inputMethod;
    void* filter; std::uint32_t option, maxTextLength; char16_t* inputTextBuffer; float posx, posy;
    std::int32_t horizontalAlignment, verticalAlignment; const char16_t* placeholder; const char16_t* title; std::int8_t reserved[16];
};
struct Ps4DialogResult { std::int32_t endstatus; std::int8_t reserved[12]; };
std::int32_t sceSysmoduleLoadModule(std::uint32_t);
std::int32_t sceSysmoduleLoadModuleInternal(std::uint32_t);
std::int32_t sceKeyboardInit();
std::int32_t sceKeyboardOpen(std::int32_t userId, std::int32_t type, std::int32_t index, void* param);
std::int32_t sceKeyboardReadState(std::int32_t handle, Ps4KeyboardData* data);
std::int32_t sceMouseInit();
std::int32_t sceMouseOpen(std::int32_t userId, std::int32_t type, std::int32_t index, Ps4MouseOpenParam* param);
std::int32_t sceMouseRead(std::int32_t handle, Ps4MouseData* data, std::int32_t count);
std::int32_t sceImeDialogInit(const Ps4ImeDialogSetting* setting, void* extended);
std::int32_t sceImeDialogGetStatus();
std::int32_t sceImeDialogGetResult(Ps4DialogResult* result);
std::int32_t sceImeDialogTerm();
void opennow_media_note(const char*);
}
static_assert(sizeof(Ps4KeyboardData)==96&&offsetof(Ps4KeyboardData,count)==20&&offsetof(Ps4KeyboardData,keycodes)==32);
static_assert(sizeof(Ps4MouseData)==40&&offsetof(Ps4MouseData,buttons)==12&&offsetof(Ps4MouseData,x)==16);
static_assert(sizeof(Ps4ImeDialogSetting)==96&&offsetof(Ps4ImeDialogSetting,inputTextBuffer)==40&&offsetof(Ps4ImeDialogSetting,title)==72);

namespace opennow::ps4hid {
namespace {
// USB HID usage -> Windows virtual key, set-1 scan code (0x1xx = extended) and US characters.
struct KeyInfo { std::uint16_t vk, scan; char normal, shifted; };
constexpr KeyInfo keyTable[0x66]={
    {},{},{},{},
    {0x41,0x1e,'a','A'},{0x42,0x30,'b','B'},{0x43,0x2e,'c','C'},{0x44,0x20,'d','D'},{0x45,0x12,'e','E'},{0x46,0x21,'f','F'},
    {0x47,0x22,'g','G'},{0x48,0x23,'h','H'},{0x49,0x17,'i','I'},{0x4a,0x24,'j','J'},{0x4b,0x25,'k','K'},{0x4c,0x26,'l','L'},
    {0x4d,0x32,'m','M'},{0x4e,0x31,'n','N'},{0x4f,0x18,'o','O'},{0x50,0x19,'p','P'},{0x51,0x10,'q','Q'},{0x52,0x13,'r','R'},
    {0x53,0x1f,'s','S'},{0x54,0x14,'t','T'},{0x55,0x16,'u','U'},{0x56,0x2f,'v','V'},{0x57,0x11,'w','W'},{0x58,0x2d,'x','X'},
    {0x59,0x15,'y','Y'},{0x5a,0x2c,'z','Z'},
    {0x31,0x02,'1','!'},{0x32,0x03,'2','@'},{0x33,0x04,'3','#'},{0x34,0x05,'4','$'},{0x35,0x06,'5','%'},
    {0x36,0x07,'6','^'},{0x37,0x08,'7','&'},{0x38,0x09,'8','*'},{0x39,0x0a,'9','('},{0x30,0x0b,'0',')'},
    {0x0d,0x1c,0,0},{0x1b,0x01,0,0},{0x08,0x0e,0,0},{0x09,0x0f,0,0},{0x20,0x39,' ',' '},
    {0xbd,0x0c,'-','_'},{0xbb,0x0d,'=','+'},{0xdb,0x1a,'[','{'},{0xdd,0x1b,']','}'},{0xdc,0x2b,'\\','|'},{0xdc,0x2b,'\\','|'},
    {0xba,0x27,';',':'},{0xde,0x28,'\'','"'},{0xc0,0x29,'`','~'},{0xbc,0x33,',','<'},{0xbe,0x34,'.','>'},{0xbf,0x35,'/','?'},
    {0x14,0x3a,0,0},
    {0x70,0x3b,0,0},{0x71,0x3c,0,0},{0x72,0x3d,0,0},{0x73,0x3e,0,0},{0x74,0x3f,0,0},{0x75,0x40,0,0},
    {0x76,0x41,0,0},{0x77,0x42,0,0},{0x78,0x43,0,0},{0x79,0x44,0,0},{0x7a,0x57,0,0},{0x7b,0x58,0,0},
    {0x2c,0x137,0,0},{0x91,0x46,0,0},{0x13,0x45,0,0},{0x2d,0x152,0,0},{0x24,0x147,0,0},{0x21,0x149,0,0},
    {0x2e,0x153,0,0},{0x23,0x14f,0,0},{0x22,0x151,0,0},{0x27,0x14d,0,0},{0x25,0x14b,0,0},{0x28,0x150,0,0},{0x26,0x148,0,0},
    {0x90,0x145,0,0},{0x6f,0x135,'/','/'},{0x6a,0x37,'*','*'},{0x6d,0x4a,'-','-'},{0x6b,0x4e,'+','+'},{0x0d,0x11c,0,0},
    {0x61,0x4f,'1','1'},{0x62,0x50,'2','2'},{0x63,0x51,'3','3'},{0x64,0x4b,'4','4'},{0x65,0x4c,'5','5'},
    {0x66,0x4d,'6','6'},{0x67,0x47,'7','7'},{0x68,0x48,'8','8'},{0x69,0x49,'9','9'},{0x60,0x52,'0','0'},{0x6e,0x53,'.','.'},
    {0xe2,0x56,'\\','|'},{0x5d,0x15d,0,0},
};
// Modifier bits of OrbisKeyboardData::mods, as keys of their own.
struct ModifierInfo { std::uint32_t bit; std::uint16_t vk, scan; };
constexpr ModifierInfo modifierTable[]={
    {0x01,0xa2,0x1d},{0x02,0xa0,0x2a},{0x04,0xa4,0x38},{0x08,0x5b,0x15b},
    {0x10,0xa3,0x11d},{0x20,0xa1,0x36},{0x40,0xa5,0x138},{0x80,0x5c,0x15c},
};
bool opened=false,keyboardLoaded=false,mouseLoaded=false,imeLoaded=false;
int userIdOf=-1,keyboardHandle=-1,mouseHandle=-1;
std::array<std::uint16_t,32> heldKeys{};unsigned heldCount=0;std::uint32_t heldMods=0,heldLocks=0;
bool keyboardOnline=false,mouseOnline=false;unsigned mouseButtonsHeld=0;
bool imeRunning=false;char16_t imeBuffer[128]{};
void note(const char* text) noexcept {opennow_media_note(text);}
bool load(std::uint32_t publicId,std::uint32_t internalId,const char* name) noexcept {
    int rc=publicId?sceSysmoduleLoadModule(publicId):-1;
    if(rc<0&&internalId)rc=sceSysmoduleLoadModuleInternal(internalId);
    char text[96];std::snprintf(text,sizeof(text),"INPUT %s module rc=%x",name,rc);note(text);
    return rc>=0;
}
bool contains(const std::uint16_t* list,unsigned count,std::uint16_t key) noexcept {
    for(unsigned i=0;i<count;++i)if(list[i]==key)return true;
    return false;
}
}

void open(int userId) noexcept {
    if(opened||userId<0)return;
    opened=true;userIdOf=userId;
    keyboardLoaded=load(0x0106,0x80000008,"keyboard");
    if(keyboardLoaded&&sceKeyboardInit()>=0) {
        keyboardHandle=sceKeyboardOpen(userId,0,0,nullptr);
        char text[64];std::snprintf(text,sizeof(text),"INPUT keyboard open handle=%x",keyboardHandle);note(text);
    }
    mouseLoaded=load(0x00a9,0,"mouse");
    if(mouseLoaded&&sceMouseInit()>=0) {
        Ps4MouseOpenParam param{};param.behavior=1;   // merged: every connected mouse
        mouseHandle=sceMouseOpen(userId,0,0,&param);
        char text[64];std::snprintf(text,sizeof(text),"INPUT mouse open handle=%x",mouseHandle);note(text);
    }
    imeLoaded=load(0x0096,0,"ime dialog");
}

unsigned keys(KeyEvent* out,unsigned capacity) noexcept {
    if(keyboardHandle<0||!out||!capacity)return 0;
    Ps4KeyboardData data{};
    if(sceKeyboardReadState(keyboardHandle,&data)<0)return 0;
    unsigned n=0;
    // The field at offset 16 is reported as always 1; it only feeds the log, never gates keys.
    const bool connected=data.connected!=0||data.count>0;
    if(connected!=keyboardOnline){keyboardOnline=connected;note(connected?"INPUT keyboard connected":"INPUT keyboard disconnected");}
    std::uint16_t now[32];unsigned nowCount=0;
    for(int i=0;i<data.count&&i<32;++i)if(data.keycodes[i]&&data.keycodes[i]<0xe0&&!contains(now,nowCount,data.keycodes[i]))now[nowCount++]=data.keycodes[i];
    const std::uint32_t mods=data.mods;
    const bool shift=(mods&0x22)!=0,caps=(data.locks&2)!=0;
    for(const auto& m:modifierTable)
        if(((mods^heldMods)&m.bit)&&n<capacity)out[n++]={m.vk,m.scan,0,(mods&m.bit)!=0,0};
    for(unsigned i=0;i<heldCount;++i)
        if(!contains(now,nowCount,heldKeys[i])&&n<capacity) {
            const auto hid=heldKeys[i];const auto& k=hid<0x66?keyTable[hid]:KeyInfo{};
            if(k.vk)out[n++]={k.vk,k.scan,hid,false,0};
        }
    for(unsigned i=0;i<nowCount;++i)
        if(!contains(heldKeys.data(),heldCount,now[i])&&n<capacity) {
            const auto hid=now[i];const auto& k=hid<0x66?keyTable[hid]:KeyInfo{};
            if(!k.vk)continue;
            const bool letter=k.normal>='a'&&k.normal<='z';
            const char ch=letter?(shift!=caps?k.shifted:k.normal):(shift?k.shifted:k.normal);
            out[n++]={k.vk,k.scan,hid,true,ch};
        }
    heldCount=nowCount;for(unsigned i=0;i<nowCount;++i)heldKeys[i]=now[i];
    heldMods=mods;heldLocks=data.locks;
    return n;
}

std::uint8_t modifiers() noexcept {
    return static_cast<std::uint8_t>(((heldMods&0x22)?modifierShift:0)|((heldMods&0x11)?modifierCtrl:0)|((heldMods&0x44)?modifierAlt:0));
}

MouseFrame mouse() noexcept {
    MouseFrame f;
    if(mouseHandle<0)return f;
    Ps4MouseData states[32];
    const int count=sceMouseRead(mouseHandle,states,32);
    if(count<=0){f.connected=mouseOnline;return f;}
    for(int i=0;i<count;++i) {
        const auto& s=states[i];
        if(!s.connected){if(mouseButtonsHeld){f.released|=mouseButtonsHeld;mouseButtonsHeld=0;}continue;}
        f.dx+=s.x;f.dy+=s.y;f.wheel+=s.wheel;
        // PS4 bits: 1 primary, 2 secondary, 4 middle, 8 and 16 extra.
        const unsigned now=((s.buttons&1)?1u<<1:0u)|((s.buttons&4)?1u<<2:0u)|((s.buttons&2)?1u<<3:0u)|((s.buttons&8)?1u<<4:0u)|((s.buttons&16)?1u<<5:0u);
        f.pressed|=now&~mouseButtonsHeld;f.released|=mouseButtonsHeld&~now;mouseButtonsHeld=now;
    }
    const bool connected=states[count-1].connected!=0;
    if(connected!=mouseOnline){mouseOnline=connected;note(connected?"INPUT mouse connected":"INPUT mouse disconnected");}
    f.connected=connected;
    return f;
}

bool keyboardConnected() noexcept {return keyboardOnline;}
bool mouseConnected() noexcept {return mouseOnline;}

bool imeOpen(const char16_t* title,const char* initial,bool search) noexcept {
    if(!imeLoaded||imeRunning||userIdOf<0)return false;
    std::memset(imeBuffer,0,sizeof(imeBuffer));
    for(unsigned i=0;initial&&initial[i]&&i+1<sizeof(imeBuffer)/sizeof(imeBuffer[0]);++i)imeBuffer[i]=static_cast<unsigned char>(initial[i]);
    Ps4ImeDialogSetting setting{};
    setting.userId=static_cast<std::uint32_t>(userIdOf);setting.type=0;setting.enterLabel=search?2:0;
    setting.maxTextLength=sizeof(imeBuffer)/sizeof(imeBuffer[0])-1;setting.inputTextBuffer=imeBuffer;
    setting.posx=1920/2.0f;setting.posy=1080/2.0f;setting.horizontalAlignment=1;setting.verticalAlignment=1;
    setting.title=title;
    const int rc=sceImeDialogInit(&setting,nullptr);
    if(rc<0){char text[64];std::snprintf(text,sizeof(text),"INPUT ime dialog init rc=%x",rc);note(text);return false;}
    imeRunning=true;return true;
}

Ime imePoll(char* out,std::size_t capacity) noexcept {
    if(!imeRunning)return Ime::idle;
    const int status=sceImeDialogGetStatus();
    if(status==1)return Ime::running;
    Ps4DialogResult result{};
    const int rc=sceImeDialogGetResult(&result);
    sceImeDialogTerm();imeRunning=false;
    if(rc<0||result.endstatus!=0||!out||!capacity)return Ime::cancelled;
    std::size_t n=0;
    for(const char16_t* p=imeBuffer;*p&&n+1<capacity;++p)if(*p>=0x20&&*p<0x7f)out[n++]=static_cast<char>(*p);
    out[n]=0;
    return Ime::done;
}

bool imeActive() noexcept {return imeRunning;}
}
