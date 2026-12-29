// Call with BusLock held. A stat failure must never be treated as absence.
struct CardFiles {
    using Path=std::string;
    bool fault=false;
    bool has(const Path& p){
        auto r=card.stat_file(p.c_str());
        if(r!=FR_OK&&r!=FR_NO_FILE)fault=true;
        return r==FR_OK;
    }
    bool drop(const Path& p){
        bool found=has(p);
        return !fault&&found&&p.size()>4&&p.substr(p.size()-4)==".CAP"&&card.erase_marker(p.c_str());
    }
    bool move(const Path& a,const Path& b){
        return !has(b)&&!fault&&card.publish_new(a.c_str(),b.c_str());
    }
    bool put(const Path& p,const uint8_t* bytes,size_t n){
        if(has(p)||fault)return false;
        return card.create_new(p.c_str(),bytes,n);
    }
    Path key(){
        uint8_t bytes[16];esp_fill_random(bytes,sizeof(bytes));
        return revision::hex(bytes,sizeof(bytes));
    }
    Path text(const Path& p){
        Path data;
        if(!card.read_checked(p,1024,[&](const uint8_t* b,size_t n){
            data.append(reinterpret_cast<const char*>(b),n);return true;
        })){fault=true;return {};}
        return data;
    }
    Path digest(const uint8_t* bytes,size_t n){
        uint8_t result[32];
        return mbedtls_sha256_ret(bytes,n,result,0)==0?revision::hex(result,32):Path{};
    }
    Path hash(const Path& p){
        mbedtls_sha256_context ctx;mbedtls_sha256_init(&ctx);
        bool ok=mbedtls_sha256_starts_ret(&ctx,0)==0&&
            card.read_checked(p,16u*1024*1024,[&](const uint8_t* b,size_t n){
                return mbedtls_sha256_update_ret(&ctx,b,n)==0;
            });
        if(!ok)fault=true;
        uint8_t result[32];
        ok=ok&&mbedtls_sha256_finish_ret(&ctx,result)==0;
        mbedtls_sha256_free(&ctx);
        return ok?revision::hex(result,32):Path{};
    }
    bool scan(unsigned id,unsigned* highest,bool expectMarker=false,bool expectPending=false,bool rejectEditConflict=false){
        FF_DIR dir{};
        const auto opened=card.open_album(&dir);
        if(card.result("opendir",opened,"/DCIM/100MYLO")!=FR_OK)return false;
        char marker[24],pending[32];
        snprintf(pending,sizeof(pending),"MYLO_%06u.JPG.TMP",id);
        snprintf(marker,sizeof(marker),"MYLO_%06u.CAP",id);
        unsigned markers=0,staged=0,editCopies=0;bool editConflict=false;
        FILINFO item{};bool ok=true;
        for(unsigned i=0;;++i){
            const auto read=f_readdir(&dir,&item);
            if(card.result("readdir",read,"/DCIM/100MYLO")!=FR_OK){ok=false;break;}
            if(!item.fname[0])break;
            if(i%128==127)delay(1);
            const auto number=reserved_number(item.fname);
            if(shot::residue(item.fname)){
                if(expectPending&&id&&!strcasecmp(item.fname,pending)&&!(item.fattrib&AM_DIR)&&++staged==1)continue;
                if(expectMarker&&!strcasecmp(item.fname,marker)&&!(item.fattrib&AM_DIR)&&++markers==1)continue;
                card.sd_policy("album-residue","/DCIM/100MYLO",item.fname);ok=false;break;
            }
            if(!number)continue;
            if(item.fattrib&AM_DIR){card.sd_policy("album-numbered-directory","/DCIM/100MYLO",item.fname);ok=false;break;}
            const auto parsed=parse_album_name(item.fname);
            if(!parsed){
                card.sd_policy("album-unknown-numbered-entry","/DCIM/100MYLO",item.fname);ok=false;break;
            }
            // EDIT files reserve their group but never consume the next
            // original-photo number.
            if(parsed->original&&highest)*highest=std::max(*highest,number);
            if(rejectEditConflict&&parsed->edit_jpeg&&parsed->photo.number==id){
                ++editCopies;
                if(parsed->photo.edit!=1||editCopies>1)editConflict=true;
            }
        }
        const auto closed=card.result("closedir",f_closedir(&dir),"/DCIM/100MYLO");
        if(closed!=FR_OK)card.close_failed=true;
        if(ok&&markers!=unsigned(expectMarker))card.sd_policy("album-marker-count","/DCIM/100MYLO");
        if(ok&&staged!=unsigned(expectPending))card.sd_policy("album-pending-count","/DCIM/100MYLO");
        if(ok&&editConflict)card.sd_policy("album-edit-conflict","/DCIM/100MYLO");
        return closed==FR_OK&&ok&&!editConflict&&markers==unsigned(expectMarker)&&staged==unsigned(expectPending);
    }
    bool listed(unsigned id,bool marker,bool staged=false){return card.clean_root()&&scan(id,nullptr,marker,staged);}
    bool conflict(unsigned id){return !card.clean_root()||!scan(id,nullptr,false,false,true);}
};
static bool gallery_sensor_raw(const PhotoReference& ref){
    if(ref.edit!=1)return false;
    CardFiles files;
    revision::Transaction<CardFiles> tx(files,ref.number);
    return revision::raw_sensor_edit_hint(tx)&&!files.fault;
}
bool restore_album(){
    // A missing parent is the only reason to create it. Never mkdir on I/O errors.
    auto parent=card.stat_file("/DCIM");
    if(parent==FR_NO_FILE){
        if(!card.mkdir("/DCIM")){card.sd_fail_no_fr_once("mkdir","/DCIM (Arduino mkdir API has no FRESULT)");return false;}
    }else if(parent!=FR_OK){card.sd_fail_fatfs_once("stat-dcim",parent,"/DCIM");return false;}
    if(!card.clean_parent("/DCIM"))return false;
    auto album=card.stat_file("/DCIM/100MYLO");
    if(album==FR_NO_FILE){
        if(!card.mkdir("/DCIM/100MYLO")){card.sd_fail_no_fr_once("mkdir","/DCIM/100MYLO (Arduino mkdir API has no FRESULT)");return false;}
    }else if(album!=FR_OK){card.sd_fail_fatfs_once("stat-album",album,"/DCIM/100MYLO");return false;}
    CardFiles files;
    const bool ok=files.listed(0,false);
    if(!ok&&strcmp(card.sd_failure_stage,"not-run")==0)card.sd_fail_fatfs_once("album-scan",FR_OK,"/DCIM/100MYLO");
    return ok;
}
