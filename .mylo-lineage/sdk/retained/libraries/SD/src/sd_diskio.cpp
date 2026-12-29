// Copyright 2015-2016 Espressif Systems (Shanghai) PTE LTD
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.
#include "sd_diskio.h"
#include "esp_system.h"
#include "sd_ordinary_gate.hpp"
#ifndef MYLO_ORDINARY_PRODUCT_PROFILE
#define MYLO_ORDINARY_PRODUCT_PROFILE 0
#endif
#ifndef MYLO_ORDINARY_CID_COMPAT_PROFILE
#define MYLO_ORDINARY_CID_COMPAT_PROFILE 0
#endif
#if MYLO_ORDINARY_PRODUCT_PROFILE && (!MYLO_DIAGNOSTICS || !MYLO_USB_CDC_ONLY || MYLO_ORDINARY_HWTEST_PROFILE || MYLO_ORDINARY_CID_COMPAT_PROFILE)
#error "Product preflight compatibility requires isolated CDC diagnostic product profile"
#endif
#if MYLO_ORDINARY_CID_COMPAT_PROFILE && (!MYLO_ORDINARY_HWTEST_PROFILE || !MYLO_DIAGNOSTICS || !MYLO_USB_CDC_ONLY)
#error "Known CID anomaly compatibility is for the disposable CDC diagnostic fixture only"
#endif
static SdOrdinaryCompatEvidence compatEvidence;
SdOrdinaryCompatEvidence sd_ordinary_compat_evidence(){return compatEvidence;}
#include <new>
#include <atomic>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
extern "C" {
    #include "ff.h"
    #include "diskio.h"
#if ESP_IDF_VERSION_MAJOR > 3
    #include "diskio_impl.h"
#endif
    //#include "esp_vfs.h"
    #include "esp_vfs_fat.h"
    char CRC7(const char* data, int length);
    unsigned short CRC16(const char* data, int length);
}

typedef enum {
    GO_IDLE_STATE           = 0,
    SEND_OP_COND            = 1,
    SEND_CID                = 2,
    SEND_RELATIVE_ADDR      = 3,
    SEND_SWITCH_FUNC        = 6,
    SEND_IF_COND            = 8,
    SEND_CSD                = 9,
    STOP_TRANSMISSION       = 12,
    SEND_STATUS             = 13,
    SET_BLOCKLEN            = 16,
    READ_BLOCK_SINGLE       = 17,
    READ_BLOCK_MULTIPLE     = 18,
    SEND_NUM_WR_BLOCKS      = 22,
    SET_WR_BLK_ERASE_COUNT  = 23,
    WRITE_BLOCK_SINGLE      = 24,
    WRITE_BLOCK_MULTIPLE    = 25,
    APP_OP_COND             = 41,
    APP_CLR_CARD_DETECT     = 42,
    APP_CMD                 = 55,
    READ_OCR                = 58,
    CRC_ON_OFF              = 59
} ardu_sdcard_command_t;

typedef struct {
    uint8_t ssPin;
    SPIClass * spi;
    int frequency;
    char * base_path;
    sdcard_type_t type;
    unsigned long sectors;
    bool supports_crc;
    int status;
    mylo_sd_ordinary::Gate ordinary;
    std::atomic<bool> retired{false};
    uintptr_t taskOwner=0;
    bool mountAttempted=false;
    // Not a general CRC bypass. Set only after triple full exact observations
    // of the one physically measured fixture anomaly in the test-only lane.
    bool compatibleCid=false;
    uint8_t crcEnableReply=0xff;
} ardu_sdcard_t;

static ardu_sdcard_t* s_cards[FF_VOLUMES] = { NULL };
// Experimental ordinary driver only: exactly one physical mount per boot.
static bool ordinaryAllocated=false;
static std::atomic<ardu_sdcard_t*> ordinary_cards[FF_VOLUMES]{};
using mylo_sd_ordinary::Cid;
using mylo_sd_ordinary::Mode;
static uintptr_t ordinaryWorker(){return reinterpret_cast<uintptr_t>(xTaskGetCurrentTaskHandle());}
static ardu_sdcard_t* ordinaryCard(uint8_t p){
    return p<FF_VOLUMES?ordinary_cards[p].load(std::memory_order_acquire):nullptr;
}
static void ordinaryPoison(ardu_sdcard_t* c){
    if(c){
        c->retired.store(true,std::memory_order_release);
        // A stale foreign task may revoke atomically, never mutate owner-only
        // gate fields or FAT status while the legitimate worker is using them.
        if(c->taskOwner==ordinaryWorker()){c->ordinary.poison();c->status=STA_NOINIT|STA_PROTECT;}
    }
}
static bool ordinaryAlive(ardu_sdcard_t* c){
    if(c&&c->taskOwner==ordinaryWorker()&&!c->retired.load(std::memory_order_acquire))return true;
    ordinaryPoison(c);return false;
}
static bool ordinaryAllow(ardu_sdcard_t* c,bool w){
    if(ordinaryAlive(c)&&c->ordinary.allow(ordinaryWorker(),w))return true;
    ordinaryPoison(c);return false;
}


#if ARDUHAL_LOG_LEVEL >= ARDUHAL_LOG_LEVEL_ERROR
const char * fferr2str[] = {
    "(0) Succeeded",
    "(1) A hard error occurred in the low level disk I/O layer",
    "(2) Assertion failed",
    "(3) The physical drive cannot work",
    "(4) Could not find the file",
    "(5) Could not find the path",
    "(6) The path name format is invalid",
    "(7) Access denied due to prohibited access or directory full",
    "(8) Access denied due to prohibited access",
    "(9) The file/directory object is invalid",
    "(10) The physical drive is write protected",
    "(11) The logical drive number is invalid",
    "(12) The volume has no work area",
    "(13) There is no valid FAT volume",
    "(14) The f_mkfs() aborted due to any problem",
    "(15) Could not get a grant to access the volume within defined period",
    "(16) The operation is rejected according to the file sharing policy",
    "(17) LFN working buffer could not be allocated",
    "(18) Number of open files > FF_FS_LOCK",
    "(19) Given parameter is invalid"
};
#endif

/*
 * SD SPI
 * */

bool sdWait(uint8_t pdrv, int timeout)
{
    if(!ordinaryAlive(ordinaryCard(pdrv)))return false;
    char resp;
    uint32_t start = millis();

    do {
        if(!ordinaryAlive(ordinaryCard(pdrv)))return false;
        resp = s_cards[pdrv]->spi->transfer(0xFF);
    } while (resp == 0x00 && (millis() - start) < (unsigned int)timeout);

    if (!resp) {
        log_w("Wait Failed");
    }
    return (resp > 0x00);
}

void sdStop(uint8_t pdrv)
{
    s_cards[pdrv]->spi->write(0xFD);
}

void sdDeselectCard(uint8_t pdrv)
{
    ardu_sdcard_t * card = s_cards[pdrv];
    digitalWrite(card->ssPin, HIGH);
}

bool sdSelectCard(uint8_t pdrv)
{
    auto* card=ordinaryCard(pdrv);
    if(!ordinaryAlive(card))return false;
    digitalWrite(card->ssPin, LOW);
    bool s = sdWait(pdrv, 500);
    if (!s) {
        log_e("Select Failed");
        digitalWrite(card->ssPin, HIGH);
        return false;
    }
    return true;
}

char sdCommand(uint8_t pdrv, char cmd, unsigned int arg, unsigned int* resp,bool singleAttempt=false)
{
    char token;
    auto* card=ordinaryCard(pdrv);
    if(!ordinaryAlive(card)||!card->ordinary.ownerIs(ordinaryWorker())){ordinaryPoison(card);return 0xFF;}

    for (int f = 0; f < (card->ordinary.hasCid()||singleAttempt?1:3); f++) {
        if (cmd == SEND_NUM_WR_BLOCKS || cmd == SET_WR_BLK_ERASE_COUNT || cmd == APP_OP_COND || cmd == APP_CLR_CARD_DETECT) {
            token = sdCommand(pdrv, APP_CMD, 0, NULL);
            sdDeselectCard(pdrv);
            if (token > 1) {
                break;
            }
            if(!sdSelectCard(pdrv)) {
                token = 0xFF;
                break;
            }
        }

        char cmdPacket[7];
        cmdPacket[0] = cmd | 0x40;
        cmdPacket[1] = arg >> 24;
        cmdPacket[2] = arg >> 16;
        cmdPacket[3] = arg >> 8;
        cmdPacket[4] = arg;
        if(card->supports_crc || cmd == GO_IDLE_STATE || cmd == SEND_IF_COND) {
            cmdPacket[5] = (CRC7(cmdPacket, 5) << 1) | 0x01;
        } else {
            cmdPacket[5] = 0x01;
        }
        cmdPacket[6] = 0xFF;

        card->spi->writeBytes((uint8_t*)cmdPacket, (cmd == STOP_TRANSMISSION)?7:6);

        for (int i = 0; i < 9; i++) {
            token = card->spi->transfer(0xFF);
            if (!(token & 0x80)) {
                break;
            }
        }

        if (token == 0xFF) {
            log_w("no token received");
            sdDeselectCard(pdrv);
            if(card->ordinary.hasCid()||singleAttempt){ordinaryPoison(card);return 0xFF;}
            delay(100);
            sdSelectCard(pdrv);
            continue;
        } else if (token & 0x08) {
            log_w("crc error");
            sdDeselectCard(pdrv);
            if(card->ordinary.hasCid()||singleAttempt){ordinaryPoison(card);return 0xFF;}
            delay(100);
            sdSelectCard(pdrv);
            continue;
        } else if (token > 1) {
            log_w("token error [%u] 0x%x", cmd, token);
            break;
        }

        if (cmd == SEND_STATUS && resp) {
            *resp = card->spi->transfer(0xFF);
        } else if ((cmd == SEND_IF_COND || cmd == READ_OCR) && resp) {
            *resp = card->spi->transfer32(0xFFFFFFFF);
        }

        break;
    }
    if (token == 0xFF) {
        log_e("Card Failed! cmd: 0x%02x", cmd);
        if(card->ordinary.hasCid())ordinaryPoison(card);
        else card->status = STA_NOINIT;
    }
    return token;
}

bool sdReadBytes(uint8_t pdrv, char* buffer, int length,unsigned* receivedCrc=nullptr)
{
    if(!ordinaryAlive(ordinaryCard(pdrv)))return false;
    char token;
    unsigned short crc;
    ardu_sdcard_t * card = s_cards[pdrv];

    uint32_t start = millis();
    do {
        token = card->spi->transfer(0xFF);
    } while (token == 0xFF && (millis() - start) < 500);

    if (token != 0xFE) {
        return false;
    }

    card->spi->transferBytes(NULL, (uint8_t*)buffer, length);
    crc = card->spi->transfer16(0xFFFF);
    if(receivedCrc)*receivedCrc=crc;
    return (!card->supports_crc || crc == CRC16(buffer, length));
}

char sdWriteBytes(uint8_t pdrv, const char* buffer, char token)
{
    ardu_sdcard_t * card = ordinaryCard(pdrv);
    if(!ordinaryAllow(card,true))return 0x0d;
    unsigned short crc = (card->supports_crc)?CRC16(buffer, 512):0xFFFF;
    if (!sdWait(pdrv, 500)) {
        return false;
    }

    if(!ordinaryAlive(card))return 0x0d;
    card->spi->write(token);
    card->spi->writeBytes((uint8_t*)buffer, 512);
    card->spi->write16(crc);
    return (card->spi->transfer(0xFF) & 0x1F);
}

/*
 * SPI SDCARD Communication
 * */

char sdTransaction(uint8_t pdrv, char cmd, unsigned int arg, unsigned int* resp)
{
    if(!sdSelectCard(pdrv)) {
        return 0xFF;
    }
    char token = sdCommand(pdrv, cmd, arg, resp);
    sdDeselectCard(pdrv);
    return token;
}

bool sdReadSector(uint8_t pdrv, char* buffer, unsigned long long sector)
{
    if(!ordinaryAllow(ordinaryCard(pdrv),false))return false;
    for (int f = 0; f < (s_cards[pdrv]->ordinary.hasCid()?1:3); f++) {
        if(!sdSelectCard(pdrv)) {
            return false;
        }
        if (!sdCommand(pdrv, READ_BLOCK_SINGLE, (s_cards[pdrv]->type == CARD_SDHC) ? sector : sector << 9, NULL)) {
            bool success = sdReadBytes(pdrv, buffer, 512);
            sdDeselectCard(pdrv);
            if (success) {
                return true;
            }
        } else {
            break;
        }
    }
    sdDeselectCard(pdrv);
    return false;
}

bool sdReadSectors(uint8_t pdrv, char* buffer, unsigned long long sector, int count)
{
    auto* c=ordinaryCard(pdrv);if(!ordinaryAllow(c,false)||c->ordinary.hasCid())return false;
    for (int f = 0; f < 3;) {
        if(!sdSelectCard(pdrv)) {
            return false;
        }

        if (!sdCommand(pdrv, READ_BLOCK_MULTIPLE, (s_cards[pdrv]->type == CARD_SDHC) ? sector : sector << 9, NULL)) {
            do {
                if (!sdReadBytes(pdrv, buffer, 512)) {
                    f++;
                    break;
                }

                sector++;
                buffer += 512;
                f = 0;
            } while (--count);

            if (sdCommand(pdrv, STOP_TRANSMISSION, 0, NULL)) {
                log_e("command failed");
                break;
            }

            sdDeselectCard(pdrv);
            if (count == 0) {
                return true;
            }
        } else {
            break;
        }
    }
    sdDeselectCard(pdrv);
    return false;
}

bool sdWriteSector(uint8_t pdrv, const char* buffer, unsigned long long sector)
{
    auto* c=ordinaryCard(pdrv);
    if(!ordinaryAllow(c,true)||!c->ordinary.hasCid())return false;
    if(!sdSelectCard(pdrv))return false;
    if(sdCommand(pdrv,WRITE_BLOCK_SINGLE,(c->type==CARD_SDHC)?sector:sector<<9,NULL)){
        sdDeselectCard(pdrv);return false;
    }
    const auto token=sdWriteBytes(pdrv,buffer,0xFE);
    if(token!=0x05||!sdWait(pdrv,500)){sdDeselectCard(pdrv);return false;}
    sdDeselectCard(pdrv);
    unsigned int response=0;
    return !sdTransaction(pdrv,SEND_STATUS,0,&response)&&response==0;
}

bool sdWriteSectors(uint8_t pdrv, const char* buffer, unsigned long long sector, int count)
{
    // No direct multi-sector retries in the ordinary branch; diskio loops
    // through checked single-sector writes, and direct bypass is denied.
    (void)buffer;(void)sector;(void)count;ordinaryPoison(ordinaryCard(pdrv));return false;
}

unsigned long sdGetSectorsCount(uint8_t pdrv)
{
    if(!ordinaryAllow(ordinaryCard(pdrv),false))return 0;
    for (int f = 0; f < 3; f++) {
        if(!sdSelectCard(pdrv)) {
            return false;
        }

        if (!sdCommand(pdrv, SEND_CSD, 0, NULL)) {
            char csd[16];
            bool success = sdReadBytes(pdrv, csd, 16);
            sdDeselectCard(pdrv);
            if (success) {
                if ((csd[0] >> 6) == 0x01) {
                    unsigned long size = (
                         ((unsigned long)(csd[7] & 0x3F) << 16)
                         | ((unsigned long)csd[8] << 8)
                         | csd[9]
                     ) + 1;
                    return size << 10;
                }
                unsigned long size = (
                     ((unsigned long)(csd[6] & 0x03) << 10)
                     | ((unsigned long)csd[7] << 2)
                     | ((csd[8] & 0xC0) >> 6)
                 ) + 1;
                size <<= ((
                     ((csd[9] & 0x03) << 1)
                     | ((csd[10] & 0x80) >> 7)
                 ) + 2);
                size <<= (csd[5] & 0x0F);
                return size >> 9;
            }
        } else {
            break;
        }
    }

    sdDeselectCard(pdrv);
    return 0;
}


namespace
{

struct AcquireSPI
{
    ardu_sdcard_t *card;
    explicit AcquireSPI(ardu_sdcard_t* card)
        : card(card)
    {
        card->spi->beginTransaction(SPISettings(card->frequency, MSBFIRST, SPI_MODE0));
    }
    AcquireSPI(ardu_sdcard_t* card, int frequency)
        : card(card)
    {
        card->spi->beginTransaction(SPISettings(frequency, MSBFIRST, SPI_MODE0));
    }
    ~AcquireSPI()
    {
        card->spi->endTransaction();
    }
private:
    AcquireSPI(AcquireSPI const&);
    AcquireSPI& operator=(AcquireSPI const&);
};

}


/*
 * FATFS API
 * */

struct CidFrameProof {
    unsigned crc16=65536,innerReceived=256,innerComputed=256,endBit=256;
    bool correctInner()const{return innerReceived==innerComputed;}
};
static bool ordinaryReadCidFrame(uint8_t pdrv,Cid& cid,CidFrameProof& proof,bool oneAttempt=false){
    auto* c=ordinaryCard(pdrv);cid={};proof={};
    if(!ordinaryAlive(c)||!c->supports_crc||!c->ordinary.ownerIs(ordinaryWorker())||!sdSelectCard(pdrv))return false;
    // SPI CMD10 is a sixteen-byte data block. Require R1 success, 0xFE token
    // and correct outer CRC16; preserve all sixteen received bytes unchanged.
    const bool good=sdCommand(pdrv,10,0,nullptr,oneAttempt)==0&&
        sdReadBytes(pdrv,reinterpret_cast<char*>(cid.data()),int(cid.size()),&proof.crc16);
    sdDeselectCard(pdrv);
    if(!good||cid==Cid{})return false;
    proof.endBit=cid[15]&1;proof.innerReceived=cid[15]>>1;
    proof.innerComputed=uint8_t(CRC7(reinterpret_cast<const char*>(cid.data()),15))&0x7f;
    return proof.endBit==1;
}
static bool knownTestAnomaly(const ardu_sdcard_t* c,const CidFrameProof& p){
#if MYLO_ORDINARY_CID_COMPAT_PROFILE || MYLO_ORDINARY_PRODUCT_PROFILE
    // EXACT single physical observation. Product probe does not grant writes;
    // ProductNv requires an independently provisioned exact source/CID permit. The accepted test-only ordinary
    // fixture does not establish that the card's internal register CRC conforms
    // to the SD specification. Other cards/anomalies remain unqualified.
    return c&&c->supports_crc&&c->crcEnableReply==1&&c->type==CARD_SDHC&&
        c->frequency==16000000&&c->sectors==61440000UL&&p.endBit==1&&
        p.crc16==57216&&p.innerReceived==0&&p.innerComputed==46;
#else
    (void)c;(void)p;return false;
#endif
}
static bool ordinaryReadCid(uint8_t pdrv,Cid& cid){
    auto* c=ordinaryCard(pdrv);CidFrameProof p;
    if(!ordinaryReadCidFrame(pdrv,cid,p))return false;
    if(p.correctInner())return !c->compatibleCid; // Previously anomalous must never silently change.
    return c->compatibleCid&&c->ordinary.hasCid()&&knownTestAnomaly(c,p)&&cid==c->ordinary.cid();
}
static void compatRecord(const CidFrameProof& p){
    compatEvidence.crc16=p.crc16;compatEvidence.crc7_rx=p.innerReceived;
    compatEvidence.crc7_calc=p.innerComputed;compatEvidence.end_bit=p.endBit;
}
static bool ordinarySame(uint8_t pdrv){
    auto* c=ordinaryCard(pdrv);
    if(!c)return false;
    if(!c->ordinary.hasCid())return c->ordinary.current()==Mode::Probe;
    Cid now{};
    if(!ordinaryReadCid(pdrv,now)||!c->ordinary.match(ordinaryWorker(),now,c->ordinary.generation())){
        ordinaryPoison(c);return false;
    }
    return true;
}
static bool ordinaryReady(uint8_t pdrv){
    if(!ordinarySame(pdrv))return false;
    unsigned int status=0;
    return sdTransaction(pdrv,SEND_STATUS,0,&status)==0&&status==0&&ordinarySame(pdrv);
}
static Cid ordinaryId(const uint8_t* bytes){
    Cid c{};if(bytes)memcpy(c.data(),bytes,c.size());return c;
}
bool sd_ordinary_probe_begin(uint8_t pdrv){
    auto* c=ordinaryCard(pdrv);return ordinaryAlive(c)&&c->ordinary.beginProbe(ordinaryWorker());
}
bool sd_ordinary_probe_id(uint8_t pdrv,uint8_t* out,uint64_t* generation){
    auto* c=ordinaryCard(pdrv);
    if(!ordinaryAlive(c)||!out||!generation||!c->ordinary.ownerIs(ordinaryWorker())||c->ordinary.current()!=Mode::Probe||
       (c->status&STA_NOINIT))return false;
    Cid cid{};
    if(c->ordinary.hasCid()){
        AcquireSPI lock(c);
        if(!ordinaryReadCid(pdrv,cid)||!c->ordinary.bind(ordinaryWorker(),cid)){ordinaryPoison(c);return false;}
    }else{
        compatEvidence={};CidFrameProof first;
        bool good=false;
        {
            AcquireSPI lock(c);
            good=ordinaryReadCidFrame(pdrv,cid,first,bool(MYLO_ORDINARY_CID_COMPAT_PROFILE || MYLO_ORDINARY_PRODUCT_PROFILE));
        }
        compatRecord(first);
        if(!good){ordinaryPoison(c);return false;}
        compatEvidence.samples=1;
        if(first.correctInner()){
            if(!c->ordinary.bind(ordinaryWorker(),cid)){ordinaryPoison(c);return false;}
            compatEvidence.mode=1;compatEvidence.exact=1;
        }else{
            if(!knownTestAnomaly(c,first)){ordinaryPoison(c);return false;}
            // Two planned *independent* observations, not retries after failed
            // transport/checks. CS high between separate clocked transactions.
            // Every response and full CID must be identical; no correction or
            // substitution of the invalid CRC field.
            for(const auto hz:{4000000,16000000}){
                Cid next{};CidFrameProof again;bool ok=false;
                {
                    AcquireSPI lock(c,hz);
                    c->spi->transfer(0xff); // CS remains high, trailing clocks.
                    ok=ordinaryReadCidFrame(pdrv,next,again,true);
                }
                if(!ok||!knownTestAnomaly(c,again)||next!=cid){
                    ordinaryPoison(c);return false;
                }
                ++compatEvidence.samples;
            }
            if(!c->ordinary.bind(ordinaryWorker(),cid)){ordinaryPoison(c);return false;}
            c->compatibleCid=true;compatEvidence.mode=2;compatEvidence.exact=1;
        }
    }
    memcpy(out,cid.data(),cid.size());*generation=c->ordinary.generation();return true;
}
bool sd_ordinary_probe_end(uint8_t pdrv){
    auto* c=ordinaryCard(pdrv);return ordinaryAlive(c)&&c->ordinary.endProbe(ordinaryWorker());
}
bool sd_ordinary_check(uint8_t pdrv,const uint8_t* cid,uint64_t generation){
    auto* c=ordinaryCard(pdrv);
    // Cheap cached check only. Physical samples performed at actual I/O
    // and lease acquisition/release. No claim of continuously pinned media.
    if(!ordinaryAlive(c)||!c->ordinary.match(ordinaryWorker(),ordinaryId(cid),generation)){ordinaryPoison(c);return false;}
    return true;
}
bool sd_ordinary_acquire(uint8_t pdrv,const uint8_t* cid,uint64_t generation,uint8_t mode){
    auto* c=ordinaryCard(pdrv);
    if(!sd_ordinary_check(pdrv,cid,generation))return false;
    AcquireSPI lock(c);
    if(!ordinarySame(pdrv)||!c->ordinary.acquire(ordinaryWorker(),ordinaryId(cid),generation,Mode(mode))){
        ordinaryPoison(c);return false;
    }
    return true;
}
bool sd_ordinary_held(uint8_t pdrv,const uint8_t* cid,uint64_t generation,uint8_t mode){
    auto* c=ordinaryCard(pdrv);return sd_ordinary_check(pdrv,cid,generation)&&c->ordinary.current()==Mode(mode);
}
bool sd_ordinary_one(uint8_t pdrv,const uint8_t* cid,uint64_t generation,bool begin,bool write){
    auto* c=ordinaryCard(pdrv);
    if(!sd_ordinary_held(pdrv,cid,generation,uint8_t(Mode::Internal)))return false;
    const bool ok=begin?c->ordinary.beginOne(ordinaryWorker(),ordinaryId(cid),generation,write):
        c->ordinary.endOne(ordinaryWorker(),ordinaryId(cid),generation);
    if(!ok)ordinaryPoison(c);
    return ok;
}
bool sd_ordinary_ready(uint8_t pdrv,const uint8_t* cid,uint64_t generation){
    auto* c=ordinaryCard(pdrv);
    if(!sd_ordinary_held(pdrv,cid,generation,uint8_t(Mode::Internal)))return false;
    AcquireSPI lock(c);
    if(!ordinaryReady(pdrv)){ordinaryPoison(c);return false;}
    return true;
}
bool sd_ordinary_release(uint8_t pdrv,const uint8_t* cid,uint64_t generation,uint8_t mode){
    auto* c=ordinaryCard(pdrv);
    if(!sd_ordinary_held(pdrv,cid,generation,mode))return false;
    AcquireSPI lock(c);
    if(!ordinarySame(pdrv)||!c->ordinary.release(ordinaryWorker(),ordinaryId(cid),generation,Mode(mode))){
        ordinaryPoison(c);return false;
    }
    return true;
}
void sd_ordinary_revoke(uint8_t pdrv){ordinaryPoison(ordinaryCard(pdrv));}

DSTATUS ff_sd_initialize(uint8_t pdrv)
{
    char token;
    unsigned int resp;
    unsigned int start;
    ardu_sdcard_t * card = ordinaryCard(pdrv);
    if(!ordinaryAllow(card,false))return STA_NOINIT|STA_PROTECT;
    if (!(card->status & STA_NOINIT)) {
        return card->status;
    }
    if(!card->ordinary.startInit(ordinaryWorker())){ordinaryPoison(card);return STA_NOINIT|STA_PROTECT;}

    AcquireSPI card_locked(card, 400000);

    digitalWrite(card->ssPin, HIGH);
    for (uint8_t i = 0; i < 20; i++) {
        card->spi->transfer(0XFF);
    }

    // Fix mount issue - sdWait fail ignored before command GO_IDLE_STATE
    digitalWrite(card->ssPin, LOW);
    if(!sdWait(pdrv, 500)){
        log_w("sdWait fail ignored, card initialize continues");
    }
    if (sdCommand(pdrv, GO_IDLE_STATE, 0, NULL) != 1){
        sdDeselectCard(pdrv);
        log_w("GO_IDLE_STATE failed");
        goto unknown_card;
    }
    sdDeselectCard(pdrv);

    token = sdTransaction(pdrv, CRC_ON_OFF, 1, NULL);
    card->crcEnableReply=uint8_t(token);
    if (token == 0x5) {
        //old card maybe
        card->supports_crc = false;
    } else if (token != 1) {
        log_w("CRC_ON_OFF failed: %u", token);
        goto unknown_card;
    }

    if (sdTransaction(pdrv, SEND_IF_COND, 0x1AA, &resp) == 1) {
        if ((resp & 0xFFF) != 0x1AA) {
            log_w("SEND_IF_COND failed: %03X", resp & 0xFFF);
            goto unknown_card;
        }

        if (sdTransaction(pdrv, READ_OCR, 0, &resp) != 1 || !(resp & (1 << 20))) {
            log_w("READ_OCR failed: %X", resp);
            goto unknown_card;
        }

        start = millis();
        do {
            token = sdTransaction(pdrv, APP_OP_COND, 0x40100000, NULL);
        } while (token == 1 && (millis() - start) < 1000);

        if (token) {
            log_w("APP_OP_COND failed: %u", token);
            goto unknown_card;
        }

        if (!sdTransaction(pdrv, READ_OCR, 0, &resp)) {
            if (resp & (1 << 30)) {
                card->type = CARD_SDHC;
            } else {
                card->type = CARD_SD;
            }
        } else {
            log_w("READ_OCR failed: %X", resp);
            goto unknown_card;
        }
    } else {
        if (sdTransaction(pdrv, READ_OCR, 0, &resp) != 1 || !(resp & (1 << 20))) {
            log_w("READ_OCR failed: %X", resp);
            goto unknown_card;
        }

        start = millis();
        do {
            token = sdTransaction(pdrv, APP_OP_COND, 0x100000, NULL);
        } while (token == 0x01 && (millis() - start) < 1000);

        if (!token) {
            card->type = CARD_SD;
        } else {
            start = millis();
            do {
                token = sdTransaction(pdrv, SEND_OP_COND, 0x100000, NULL);
            } while (token != 0x00 && (millis() - start) < 1000);

            if (token == 0x00) {
                card->type = CARD_MMC;
            } else {
                log_w("SEND_OP_COND failed: %u", token);
                goto unknown_card;
            }
        }
    }

    if (card->type != CARD_MMC) {
        if (sdTransaction(pdrv, APP_CLR_CARD_DETECT, 0, NULL)) {
            log_w("APP_CLR_CARD_DETECT failed");
            goto unknown_card;
        }
    }

    if (card->type != CARD_SDHC) {
        if (sdTransaction(pdrv, SET_BLOCKLEN, 512, NULL) != 0x00) {
            log_w("SET_BLOCKLEN failed");
            goto unknown_card;
        }
    }

    card->sectors = sdGetSectorsCount(pdrv);

    if (card->frequency > 25000000) {
        card->frequency = 25000000;
    }

    if(!card->ordinary.finishInit(ordinaryWorker(),true)){ordinaryPoison(card);return STA_NOINIT|STA_PROTECT;}
    card->status &= ~STA_NOINIT;
    return card->status;

unknown_card:
    card->ordinary.finishInit(ordinaryWorker(),false);
    ordinaryPoison(card);card->type = CARD_UNKNOWN;
    return card->status;
}

DSTATUS ff_sd_status(uint8_t pdrv)
{
    auto* c=ordinaryCard(pdrv);
    if(!ordinaryAllow(c,false))return STA_NOINIT|STA_PROTECT;
    AcquireSPI lock(c);
    if(!ordinaryReady(pdrv)){ordinaryPoison(c);return STA_NOINIT|STA_PROTECT;}
    return c->status|(c->ordinary.allow(ordinaryWorker(),true)?0:STA_PROTECT);
}

DRESULT ff_sd_read(uint8_t pdrv, uint8_t* buffer, DWORD sector, UINT count)
{
    auto* c=ordinaryCard(pdrv);
    if(!ordinaryAllow(c,false)||!buffer||!count||(c->status&STA_NOINIT))return RES_NOTRDY;
    if(c->sectors&&(sector>=c->sectors||count>c->sectors-sector)){ordinaryPoison(c);return RES_PARERR;}
    AcquireSPI lock(c);
    for(UINT i=0;i<count;++i){
        if(!ordinarySame(pdrv)||!sdReadSector(pdrv,reinterpret_cast<char*>(buffer)+size_t(i)*512,sector+i)||
           !ordinarySame(pdrv)){ordinaryPoison(c);return RES_ERROR;}
    }
    return RES_OK;
}

DRESULT ff_sd_write(uint8_t pdrv, const uint8_t* buffer, DWORD sector, UINT count)
{
    auto* c=ordinaryCard(pdrv);
    if(!ordinaryAllow(c,true))return RES_WRPRT;
    if(!c->ordinary.hasCid()||!buffer||!count||(c->status&STA_NOINIT)||!c->sectors||
       sector>=c->sectors||count>c->sectors-sector){ordinaryPoison(c);return RES_NOTRDY;}
    AcquireSPI lock(c);
    for(UINT i=0;i<count;++i){
        if(!ordinarySame(pdrv)||!sdWriteSector(pdrv,reinterpret_cast<const char*>(buffer)+size_t(i)*512,sector+i)||
           !ordinarySame(pdrv)){ordinaryPoison(c);return RES_ERROR;}
    }
    return RES_OK;
}

DRESULT ff_sd_ioctl(uint8_t pdrv, uint8_t cmd, void* buff)
{
    auto* c=ordinaryCard(pdrv);
    if(!ordinaryAllow(c,cmd==CTRL_SYNC))return RES_NOTRDY;
    switch(cmd) {
    case CTRL_SYNC:
        {
            AcquireSPI lock(c);
            if(ordinaryReady(pdrv))return RES_OK;
            ordinaryPoison(c);
        }
        return RES_ERROR;
    case GET_SECTOR_COUNT:
        *((unsigned long*) buff) = s_cards[pdrv]->sectors;
        return RES_OK;
    case GET_SECTOR_SIZE:
        *((WORD*) buff) = 512;
        return RES_OK;
    case GET_BLOCK_SIZE:
        *((uint32_t*)buff) = 1;
        return RES_OK;
    }
    return RES_PARERR;
}

bool sd_read_raw(uint8_t pdrv, uint8_t* buffer, DWORD sector)
{
    return ff_sd_read(pdrv, buffer, sector, 1) == ESP_OK;
}

bool sd_write_raw(uint8_t pdrv, uint8_t* buffer, DWORD sector)
{
    return ff_sd_write(pdrv, buffer, sector, 1) == ESP_OK;
}

/*
 * Public methods
 * */

uint8_t sdcard_uninit(uint8_t pdrv)
{
    ardu_sdcard_t * card = ordinaryCard(pdrv);
    if (!card||card->taskOwner!=ordinaryWorker()){ordinaryPoison(card);return 1;}
    ordinaryPoison(card); // No physical command on retired drive.
    ff_diskio_register(pdrv, NULL);
    // Retired card and its published pointer live until cold boot.
    esp_err_t err = ESP_OK;
    if (card->base_path) {
        err = esp_vfs_fat_unregister_path(card->base_path);
        free(card->base_path);
    }
    // Deliberately retain one retired card object: stale descriptors must not see UAF or recycled drive.
    card->base_path=nullptr;
    return err;
}

uint8_t sdcard_init(uint8_t cs, SPIClass * spi, int hz)
{

    if(ordinaryAllocated)return 0xFF;
    uint8_t pdrv = 0xFF;
    if (ff_diskio_get_drive(&pdrv) != ESP_OK || pdrv == 0xFF) {
        return pdrv;
    }

    auto* card=new(std::nothrow) ardu_sdcard_t{};
    if(!card)return 0xFF;
    card->taskOwner=ordinaryWorker();
    if(!card->ordinary.start(card->taskOwner)){delete card;return 0xFF;}
    ordinaryAllocated=true;
    card->base_path = NULL;
    card->frequency = hz;
    card->spi = spi;
    card->ssPin = cs;

    card->supports_crc = true;
    card->type = CARD_NONE;
    card->status = STA_NOINIT;

    pinMode(card->ssPin, OUTPUT);
    digitalWrite(card->ssPin, HIGH);

    s_cards[pdrv] = card;
    ordinary_cards[pdrv].store(card,std::memory_order_release);

    static const ff_diskio_impl_t sd_impl = {
        .init = &ff_sd_initialize,
        .status = &ff_sd_status,
        .read = &ff_sd_read,
        .write = &ff_sd_write,
        .ioctl = &ff_sd_ioctl
    };
    ff_diskio_register(pdrv, &sd_impl);

    return pdrv;
}

uint8_t sdcard_unmount(uint8_t pdrv)
{
    ardu_sdcard_t * card = ordinaryCard(pdrv);
    if (!card||card->taskOwner!=ordinaryWorker()){ordinaryPoison(card);return 1;}
    ordinaryPoison(card);
    card->type = CARD_NONE;

    char drv[3] = {(char)('0' + pdrv), ':', 0};
    f_mount(NULL, drv, 0);
    return 0;
}

bool sdcard_mount(uint8_t pdrv, const char* path, uint8_t max_files, bool format_if_empty)
{
    auto* card=ordinaryCard(pdrv);
    if(!card||format_if_empty||card->mountAttempted||!card->ordinary.beginProbe(ordinaryWorker())){
        ordinaryPoison(card);return false;
    }
    card->mountAttempted=true;
    if(card->base_path){
        free(card->base_path);
    }
    card->base_path = strdup(path);

    FATFS* fs;
    char drv[3] = {(char)('0' + pdrv), ':', 0};
    esp_err_t err = esp_vfs_fat_register(path, drv, max_files, &fs);
    if (err == ESP_ERR_INVALID_STATE) {
        log_e("esp_vfs_fat_register failed 0x(%x): SD is registered.", err);
        return false;
    } else if (err != ESP_OK) {
        log_e("esp_vfs_fat_register failed 0x(%x)", err);
        return false;
    }

    FRESULT res = f_mount(fs, drv, 1);
    if (res != FR_OK) {
        log_e("f_mount failed: %s", fferr2str[res]);
        ordinaryPoison(card);
        esp_vfs_fat_unregister_path(path);
        return false;
    }
    AcquireSPI lock(card);
    card->sectors = sdGetSectorsCount(pdrv);
    return true;
}

uint32_t sdcard_num_sectors(uint8_t pdrv)
{
    auto* c=ordinaryCard(pdrv);return c&&!c->retired.load()?c->sectors:0;
}

uint32_t sdcard_sector_size(uint8_t pdrv)
{
    auto* c=ordinaryCard(pdrv);return c&&!c->retired.load()?512:0;
}

sdcard_type_t sdcard_type(uint8_t pdrv)
{
    auto* c=ordinaryCard(pdrv);return c&&!c->retired.load()?c->type:CARD_NONE;
}
