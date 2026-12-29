#pragma once
#include "ordinary_journal.hpp"
#include "registered_probe.hpp"

// One explicitly prepared disposable card. No service/wire entry; no
// automatic retry, erase or formatting. The marker is durably consumed
// before the namespace is first created. A failed factory blocks this boot.
namespace mylo::hwtest {
enum class NamespaceState { Absent, Present, Error };
struct Headroom {size_t free=0,total=0;};
inline constexpr bool canEnroll(Headroom h){return h.total>=384&&h.free>=352&&h.free<=h.total;}
enum class Stage { Blocked, Admitted, Enrolled };
// Explicit read-only first-stage test. No factory capability: may only
// inspect absent namespace capacity and complete synthetic fixture proof.
template<class Io> bool virginPreflight(Io& io){
    return io.namespaceState()==NamespaceState::Absent&&canEnroll(io.headroom())&&io.probe(true);
}

// This diagnostic has no factory or recovery path. Only an already sealed
// genesis and the whole disposable fixture can enter its read-only boot.
template<class Io> Stage registeredBoot(Io& io){
    auto stop=[&]{io.block();return Stage::Blocked;};
    if(!registeredCheckpoint("before_namespace")||io.namespaceState()!=NamespaceState::Present||
       !canEnroll(io.headroom())||!registeredCheckpoint("after_namespace"))return stop();
    if(!registeredCheckpoint("before_registered_fixture")||!io.probeRegistered()||
       !registeredCheckpoint("after_registered_fixture"))return stop();
    if(!registeredCheckpoint("before_genesis")||!io.registeredGenesis()||
       !registeredCheckpoint("after_genesis"))return stop();
    if(!registeredCheckpoint("before_managed_attach")||!io.admit()||
       !registeredCheckpoint("after_managed_attach"))return stop();
    return Stage::Admitted;
}

template<class Io> Stage boot(Io& io,bool physicalGesture){
    const auto ns=io.namespaceState();
    if(ns==NamespaceState::Error)return Stage::Blocked;
    if(ns==NamespaceState::Present)
        return io.probe(false)&&io.admit()?Stage::Admitted:Stage::Blocked;
    if(!physicalGesture||!canEnroll(io.headroom())||!io.probe(true)||
       !io.consumeMarker()||!io.arm()||!io.provision()||!io.admit())return Stage::Blocked;
    return Stage::Enrolled;
}
}
