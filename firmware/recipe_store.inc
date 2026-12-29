// Main loop owns the bank and all settings transitions. NVS keys hold
// independent snapshots so loss of power leaves a complete previous bank.
namespace recipes {
static int active=-1;
static const char* key(int slot){return slot?"looksB":"looksA";}
static bool read(Preferences& prefs,int slot,RecipeBytes& bytes){
    return prefs.getBytesLength(key(slot))==bytes.size() &&
           prefs.getBytes(key(slot),bytes.data(),bytes.size())==bytes.size();
}
static void load(){
    RecipeBytes a{},b{};
    Preferences prefs;
    if(prefs.begin("mylo",true)){
        if(!read(prefs,0,a))a={};
        if(!read(prefs,1,b))b={};
        prefs.end();
    }
    active=newest_bank(a,b,recipe_bank());
}
static bool store(unsigned slot,const Recipe& recipe){
    if(sdboard::readOnlySettings())return false;
    auto next=recipe_bank();
    next.slots[slot]=recipe;++next.generation;
    const auto bytes=encode_bank(next);
    const int inactive=active==0?1:0;
    Preferences prefs;
    if(!prefs.begin("mylo",false))return false;
    RecipeBytes check{};
    const bool ok=prefs.putBytes(key(inactive),bytes.data(),bytes.size())==bytes.size() &&
        read(prefs,inactive,check)&&bytes==check&&decode_bank(check,next);
    prefs.end();
    if(ok){active=inactive;recipe_bank()=next;}
    return ok;
}
static String json(){
    String data;data.reserve(450);data+='[';
    for(int i=0;i<4;++i){
        if(i)data+=',';
        const Recipe& r=recipe_bank().slots[i];
        if(!r.name[0]){data+="null";continue;}
        char buf[128];
        snprintf(buf,sizeof buf,R"({"version":1,"name":"%s","base":%u,"p":[%d,%d,%d,%d]})",
            r.name,unsigned(r.base),int(r.p[0]),int(r.p[1]),int(r.p[2]),int(r.p[3]));
        data+=buf;
    }
    data+=']';return data;
}
static bool integer(const cJSON* n,int minval,int maxval){
    return cJSON_IsNumber(n)&&n->valuedouble==n->valueint&&n->valueint>=minval&&n->valueint<=maxval;
}
static bool parse(const cJSON* root,unsigned& slot,Recipe& r){
    const auto* index=cJSON_GetObjectItemCaseSensitive(root,"slot");
    const auto* value=cJSON_GetObjectItemCaseSensitive(root,"recipe");
    if(!integer(index,0,3))return false;
    slot=index->valueint;r={};
    if(cJSON_IsNull(value))return true;
    if(!cJSON_IsObject(value)||cJSON_GetArraySize(value)!=4)return false;
    const auto* base=cJSON_GetObjectItemCaseSensitive(value,"base");
    const auto* name=cJSON_GetObjectItemCaseSensitive(value,"name");
    const auto* params=cJSON_GetObjectItemCaseSensitive(value,"p");
    if(!integer(cJSON_GetObjectItemCaseSensitive(value,"version"),1,1)||!integer(base,0,5)||
       !cJSON_IsString(name)||strlen(name->valuestring)>32||!cJSON_IsArray(params)||cJSON_GetArraySize(params)!=4)return false;
    strcpy(r.name,name->valuestring);r.base=base->valueint;
    for(int i=0;i<4;++i){
        auto* v=cJSON_GetArrayItem(params,i);
        if(!integer(v,-100,100))return false;
        r.p[i]=v->valueint;
    }
    return recipe_valid(r);
}
// The small command grammar does not need escape sequences. Both senders
// write UTF-8 directly. Bound nesting before giving a request to cJSON.
static bool bounded(const char* data,size_t length){
    unsigned depth=0;
    for(size_t i=0;i<length;++i){
        const char c=data[i];
        if(!c||c=='\\')return false;
        if((c=='['||c=='{')&&++depth>3)return false;
        if(c==']'||c=='}'){if(!depth)return false;--depth;}
    }
    return !depth;
}
}
