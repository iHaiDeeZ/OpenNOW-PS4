// SPDX-License-Identifier: GPL-3.0-or-later
// PC probe: runs the PS4 app's own login, catalog, cloud session and signaling
// code on Linux (WSL) so session problems can be reproduced without a console.
// It stops at the WebRTC offer: there is no media stack here.
//
//   pc-probe [library-index] [--keep]
//
// Data comes from $OPENNOW_PC_DIR (default ~/onow-pc): account.bin copied from
// the console. Tokens, SDP bodies and addresses are never printed.
#include "../../src/app_storage.h"
#include "../../src/cloud.hpp"
#include "../../src/gfn.hpp"
#include "../../src/http.hpp"
#include "../../src/stream/WebSocketClient.hpp"
#include "../../src/vendor/cJSON.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <thread>
#include <vector>

using namespace opennow;

namespace {
std::uint64_t seconds() {return static_cast<std::uint64_t>(std::time(nullptr));}
void sleepMs(int ms) {std::this_thread::sleep_for(std::chrono::milliseconds(ms));}
const char* cloudState(CloudState s) {
    static const char* names[]={"idle","loading","catalog","starting","queued","ready","failed"};
    return names[static_cast<int>(s)];
}
std::string queryComponent(const std::string& value) {
    std::string out;constexpr char hex[]="0123456789ABCDEF";
    for(unsigned char c:value) {
        if((c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='-'||c=='_'||c=='.'||c=='~')out+=static_cast<char>(c);
        else {out+='%';out+=hex[c>>4];out+=hex[c&15];}
    }
    return out;
}
const char* text(const cJSON* j,const char* k) {auto* v=cJSON_GetObjectItemCaseSensitive(j,k);return cJSON_IsString(v)?v->valuestring:"";}

// The same wire contract as Stream::start / Stream::message, minus WebRTC.
bool signaling(const Session& s,const char* device,int waitSeconds) {
    std::string url=s.signaling;
    auto q=url.find('?');if(q!=std::string::npos)url.resize(q);
    while(!url.empty()&&url.back()=='/')url.pop_back();
    if(url.size()<8||url.substr(url.size()-8)!="/sign_in")url+="/sign_in";
    const std::string name=std::string("opennow-")+device;
    url+="?peer_id="+queryComponent(name)+"&version=3.0&peer_role=1&pairing_id="+queryComponent(s.id);
    WebSocketClient ws(url);
    ws.set_custom_headers({"Origin: https://play.geforcenow.com",std::string("Sec-WebSocket-Protocol: x-nv-sessionid.")+s.id,
                           "User-Agent: Mozilla/5.0 (Windows NT 10.0; Win64; x64) Chrome/131.0.0.0 Safari/537.36"});
    int peerId=0,ack=0;bool offer=false;unsigned received=0;
    ws.set_on_message([&](const std::string& m) {
        ++received;
        auto* root=cJSON_ParseWithLength(m.c_str(),m.size());
        if(!cJSON_IsObject(root)){std::printf("  SIG rx non-JSON bytes=%zu\n",m.size());cJSON_Delete(root);return;}
        auto* info=cJSON_GetObjectItemCaseSensitive(root,"peer_info");auto* id=cJSON_GetObjectItemCaseSensitive(info,"id");
        if(cJSON_IsNumber(id)&&name==text(info,"name"))peerId=id->valueint;
        auto* ackid=cJSON_GetObjectItemCaseSensitive(root,"ackid");
        if(cJSON_IsNumber(ackid)&&(!cJSON_IsNumber(id)||id->valueint!=peerId))ws.send_message("{\"ack\":"+std::to_string(ackid->valueint)+"}");
        auto* hb=cJSON_GetObjectItemCaseSensitive(root,"hb");
        if(cJSON_IsNumber(hb)&&hb->valueint){std::printf("  SIG rx hb\n");ws.send_message("{\"hb\":1}");cJSON_Delete(root);return;}
        if(auto* error=cJSON_GetObjectItemCaseSensitive(root,"error");error&&!cJSON_IsNull(error))
            std::printf("  SIG rx error: %.80s\n",cJSON_IsString(error)?error->valuestring:"(non-string)");
        else if(auto* msg=cJSON_GetObjectItemCaseSensitive(root,"peer_msg")) {
            const std::string nested=text(msg,"msg");auto* data=cJSON_ParseWithLength(nested.c_str(),nested.size());
            const char* type=cJSON_IsObject(data)?text(data,"type"):"";
            std::printf("  SIG rx peer_msg type=%s bytes=%zu%s\n",*type?type:"-",nested.size(),cJSON_GetObjectItemCaseSensitive(data,"candidate")?" (ICE candidate)":"");
            if(!std::strcmp(type,"offer")) {
                offer=true;const std::string sdp=text(data,"sdp");std::size_t at=0;
                while(at<sdp.size()){auto end=sdp.find('\n',at);if(end==std::string::npos)end=sdp.size();
                    const auto line=sdp.substr(at,end-at);if(line.rfind("m=",0)==0||line.rfind("a=rtpmap:",0)==0)std::printf("    %s\n",line.c_str());at=end+1;}
            }
            cJSON_Delete(data);
        } else if(info)std::printf("  SIG rx peer_info id=%d name=%s\n",cJSON_IsNumber(id)?id->valueint:-1,name==text(info,"name")?"(ours)":"(server)");
        else if(cJSON_GetObjectItemCaseSensitive(root,"ack"))std::printf("  SIG rx ack\n");
        else std::printf("  SIG rx other bytes=%zu\n",m.size());
        cJSON_Delete(root);
    });
    std::printf("Signaling: connecting (route %d)...\n",static_cast<int>(s.signalingSource));
    if(!ws.connect()){std::printf("Signaling: connect failed: %s\n",ws.get_last_error().c_str());return false;}
    std::printf("Signaling: connected, sending peer_info (v3)\n");
    {
        auto* root=cJSON_CreateObject();cJSON_AddNumberToObject(root,"ackid",++ack);auto* info=cJSON_AddObjectToObject(root,"peer_info");
        cJSON_AddStringToObject(info,"browser","Chrome");cJSON_AddStringToObject(info,"browserVersion","131.0.0.0");cJSON_AddBoolToObject(info,"connected",true);
        cJSON_AddNumberToObject(info,"id",peerId);cJSON_AddStringToObject(info,"name",name.c_str());cJSON_AddNumberToObject(info,"peer_role",1);
        const auto resolution=std::to_string(s.settings.width)+"x"+std::to_string(s.settings.height);cJSON_AddStringToObject(info,"resolution",resolution.c_str());
        cJSON_AddNumberToObject(info,"version",3);cJSON_AddStringToObject(info,"signalingVersion","3.0");
        char* out=cJSON_PrintUnformatted(root);ws.send_message(out);cJSON_free(out);cJSON_Delete(root);
    }
    const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(waitSeconds);auto nextHb=std::chrono::steady_clock::now()+std::chrono::seconds(2);
    while(std::chrono::steady_clock::now()<end&&!offer) {
        ws.poll();
        if(!ws.is_connected()){std::printf("Signaling: disconnected: %s\n",ws.get_last_error().c_str());break;}
        if(std::chrono::steady_clock::now()>=nextHb){ws.send_message("{\"hb\":1}");nextHb+=std::chrono::seconds(2);}
        sleepMs(20);
    }
    std::printf(offer?"Signaling: OFFER RECEIVED after %u messages\n":"Signaling: no offer after %u messages\n",received);
    ws.disconnect();
    return offer;
}
}

// Prints the profile fields of every session on the account (no IDs, hosts or tokens).
void printField(const cJSON* parent,const char* key) {
    const auto* value=cJSON_GetObjectItemCaseSensitive(parent,key);
    if(!value){std::printf("    %s: (absent)\n",key);return;}
    char* out=cJSON_PrintUnformatted(value);std::printf("    %s: %.600s\n",key,out?out:"?");cJSON_free(out);
}
std::size_t dumpSessions(Http& http,const char* jwt,const char* device,bool stop) {
    std::vector<std::string> bases{"https://prod.cloudmatchbeta.nvidiagrid.net/"};
    {
        auto r=Http::request(&http,"GET","https://prod.cloudmatchbeta.nvidiagrid.net/v2/serverInfo",nullptr,jwt,device);
        auto* root=r.body?cJSON_ParseWithLength(r.body,r.length):nullptr;const cJSON* m;
        cJSON_ArrayForEach(m,cJSON_GetObjectItemCaseSensitive(root,"metaData")){const char* v=text(m,"value");if(!std::strncmp(v,"https://",8))bases.push_back(std::string(v)+"/");}
        cJSON_Delete(root);
    }
    std::vector<std::pair<std::string,std::string>> found;
    for(const auto& base:bases) {
        auto r=Http::request(&http,"GET",(base+"v2/session").c_str(),nullptr,jwt,device);
        auto* root=r.body?cJSON_ParseWithLength(r.body,r.length):nullptr;const cJSON* s;
        cJSON_ArrayForEach(s,cJSON_GetObjectItemCaseSensitive(root,"sessions")) {
            const std::string id=text(s,"sessionId");bool seen=false;for(auto& f:found)seen|=f.first==id;if(seen)continue;
            found.push_back({id,base});
            const auto* request=cJSON_GetObjectItemCaseSensitive(s,"sessionRequestData");
            std::printf("  Session #%zu status=%d\n",found.size(),cJSON_GetObjectItemCaseSensitive(s,"status")?cJSON_GetObjectItemCaseSensitive(s,"status")->valueint:-1);
            for(const char* key:{"streamerVersion","sdkVersion","clientPlatformName","appLaunchMode","secureRTSPSupported","requestedStreamingFeatures","clientRequestMonitorSettings"})printField(request,key);
            const cJSON* meta;cJSON_ArrayForEach(meta,cJSON_GetObjectItemCaseSensitive(request,"metaData"))if(std::strcmp(text(meta,"key"),"SubSessionId"))std::printf("    meta %s=%s\n",text(meta,"key"),text(meta,"value"));
            for(const char* key:{"finalizedStreamingFeatures","negotiatedStreamProfile","monitorSettings","streamingFeatures"})printField(s,key);
            const cJSON* c;cJSON_ArrayForEach(c,cJSON_GetObjectItemCaseSensitive(s,"connectionInfo")){const char* p=text(c,"resourcePath");const char* sc=std::strstr(p,"://");
                std::printf("    conn usage=%d protocol=%d port=%d scheme=%s\n",cJSON_GetObjectItemCaseSensitive(c,"usage")?cJSON_GetObjectItemCaseSensitive(c,"usage")->valueint:-1,
                    cJSON_GetObjectItemCaseSensitive(c,"appLevelProtocol")?cJSON_GetObjectItemCaseSensitive(c,"appLevelProtocol")->valueint:-1,
                    cJSON_GetObjectItemCaseSensitive(c,"port")?cJSON_GetObjectItemCaseSensitive(c,"port")->valueint:-1,sc?std::string(p,sc-p).c_str():"-");}
        }
        cJSON_Delete(root);
    }
    if(found.empty())std::printf("  No session found by direct listing.\n");
    if(stop)for(auto& f:found) {
        auto r=Http::request(&http,"DELETE",(f.second+"v2/session/"+f.first).c_str(),nullptr,jwt,device);
        std::printf("  Stop session: HTTP %ld\n",r.status);
    }
    return found.size();
}
// Membership tier and play time, as desktop OpenNOW reads them.
void membership(Http& http,const char* jwt,const char* device,const char* user) {
    std::string vpc="GFN-PC";
    {
        auto r=Http::request(&http,"GET","https://prod.cloudmatchbeta.nvidiagrid.net/v2/serverInfo",nullptr,jwt,device);
        auto* root=r.body?cJSON_ParseWithLength(r.body,r.length):nullptr;
        if(const char* id=text(cJSON_GetObjectItemCaseSensitive(root,"requestStatus"),"serverId");*id)vpc=id;
        cJSON_Delete(root);
    }
    const std::string url="https://mes.geforcenow.com/v4/subscriptions?serviceName=gfn_pc&languageCode=en_US&vpcId="+queryComponent(vpc)+"&userId="+queryComponent(user);
    auto r=Http::request(&http,"GET",url.c_str(),nullptr,jwt,device);
    auto* root=r.body?cJSON_ParseWithLength(r.body,r.length):nullptr;
    std::printf("Membership: HTTP %ld",r.status);
    for(const char* key:{"membershipTier","type","subType","remainingTimeInMinutes","totalTimeInMinutes","allottedTimeInMinutes","currentSpanStartDateTime","currentSpanEndDateTime","state","status"}) {
        const auto* v=cJSON_GetObjectItemCaseSensitive(root,key);if(!v)continue;
        char* out=cJSON_PrintUnformatted(v);std::printf(" %s=%s",key,out?out:"?");cJSON_free(out);
    }
    std::printf("\n");
    const cJSON* item;cJSON_ArrayForEach(item,root)if(item->string&&(std::strstr(item->string,"imit")||std::strstr(item->string,"Limit"))){char* out=cJSON_PrintUnformatted(item);std::printf("  %s=%.200s\n",item->string,out?out:"?");cJSON_free(out);}
    cJSON_Delete(root);
}

int main(int argc,char** argv) {
    int pick=-1;bool keep=false,stopExisting=false;
    for(int i=1;i<argc;++i){if(!std::strcmp(argv[i],"--keep"))keep=true;else if(!std::strcmp(argv[i],"--stop-existing"))stopExisting=true;else pick=std::atoi(argv[i]);}
    static Http http;
    static Http discovery[Cloud::maxDiscoveryWorkers];
    static Login login(Http::request,&http,OPENNOW_ACCOUNT_PATH);
    char device[37]{};
    std::printf("Login: restoring %s\n",OPENNOW_ACCOUNT_PATH);
    login.restore(device,seconds());
    for(int i=0;i<300&&login.view().state!=State::authenticated;++i) {
        const auto s=login.view().state;
        if(s==State::failed||s==State::denied||s==State::expired||s==State::idle||s==State::cancelled){std::printf("Login: %s\n",login.view().message);return 1;}
        login.tick(seconds());sleepMs(100);
    }
    if(login.view().state!=State::authenticated){std::printf("Login: timed out (%s)\n",login.view().message);return 1;}
    std::printf("Login: signed in\n");
    static Cloud cloud(Http::request,&http,Http::allowCloudEndpoint);
    void* contexts[Cloud::maxDiscoveryWorkers];for(unsigned i=0;i<Cloud::maxDiscoveryWorkers;++i)contexts[i]=&discovery[i];
    cloud.setDiscoveryContexts(contexts,Cloud::maxDiscoveryWorkers);

    StreamSettings settings; // the app defaults: 1920x1080, 30 fps, H.264
    std::printf("Recovery: checking for an existing session...\n");
    const auto recovered=cloud.recover(login.cloudToken(),device,seconds(),settings,2);
    std::printf("Recovery: result=%d state=%s message=%s\n",static_cast<int>(recovered),cloudState(cloud.view().state),cloud.view().message);
    if(recovered!=RecoveryResult::none){
        std::printf("An existing session is on the account.\n");
        const auto sessions=dumpSessions(http,login.cloudToken(),device,stopExisting);
        if(sessions&&!stopExisting){std::printf("Run with --stop-existing to end it.\n");return 1;}
        if(sessions)return 0;
        std::printf("Recovery was incomplete but no session is listed; continuing.\n");
    }
    membership(http,login.cloudToken(),device,login.userId());

    // Same order as the app: browse first (it also discovers the catalog route), then the library.
    cloud.load(login.cloudToken(),device);
    cloud.loadPage(CatalogSource::library,0,login.cloudToken(),device);
    const bool useLibrary=cloud.library().count>0;
    const auto& list=useLibrary?cloud.library():cloud.view();
    std::printf("%s: %u games (state %s: %s)\n",useLibrary?"Library":"Browse",list.count,cloudState(cloud.view().state),cloud.view().message);
    for(unsigned i=0;i<list.count&&i<24;++i)std::printf("  [%u] %s (%s)%s\n",i,list.games[i].title,list.games[i].store,list.games[i].owned?" owned":"");
    if(pick<0){std::printf("Pass an index to launch it.\n");return 0;}
    if(static_cast<unsigned>(pick)>=list.count){std::printf("No game at index %d\n",pick);return 1;}

    std::printf("Launch: %s\n",list.games[pick].title);
    cloud.launchEntry(useLibrary?CatalogSource::library:CatalogSource::browse,static_cast<unsigned>(pick),login.cloudToken(),device,seconds(),settings,2);
    std::string last;
    const auto deadline=seconds()+300;
    while(seconds()<deadline) {
        const auto& v=cloud.view();
        const std::string now=std::string(cloudState(v.state))+": "+v.message;
        if(now!=last){std::printf("Cloud: %s\n",now.c_str());last=now;}
        if(v.state==CloudState::ready||v.state==CloudState::failed)break;
        cloud.tick(login.cloudToken(),device,seconds());sleepMs(250);
    }
    bool offer=false;
    if(cloud.view().state==CloudState::ready)offer=signaling(cloud.session(),device,45);
    if(*cloud.session().id&&!keep) {
        std::printf("Stopping the cloud session...\n");
        std::printf(cloud.stop(login.cloudToken(),device)?"Stopped.\n":"Stop failed: %s\n",cloud.view().message);
    }
    return offer?0:2;
}
