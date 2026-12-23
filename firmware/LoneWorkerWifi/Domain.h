#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>
namespace domain {
enum class Kind : uint8_t { CheckIn=1, CheckOut, Concern, SOS, Overdue };
enum class Receipt : uint8_t { Pending=0, Accepted, Acknowledged };
constexpr size_t CAPACITY=24;
constexpr uint32_t MAGIC=0x4c573031;
struct Event {
  uint32_t id, visit, incident, uptime;
  Kind kind;
  Receipt receipt;
  bool privacy;
};
struct State {
  uint32_t magic=MAGIC, next=1, visit=0, incident=0;
  bool sos=false, overdue=false;
  uint8_t count=0;
  Event events[CAPACITY]{};
};
inline bool alert(Kind k) { return k==Kind::Concern || k==Kind::SOS; }
inline const char* name(Kind k) {
  switch(k) {
    case Kind::CheckIn:return "visit.started";
    case Kind::CheckOut:return "visit.ended";
    case Kind::Concern:return "alert.concern";
    case Kind::SOS:return "alert.sos_test";
    case Kind::Overdue:return "visit.overdue_local";
  }
  return "unknown";
}
// Accepted routine events can be retired; alerts remain until explicitly acknowledged.
// Never silently evict pending events. Reserve four slots for safety events.
inline bool append(State& s, Kind k, bool privacy, uint32_t now, Event& out) {
  if(s.next==0 || s.next==UINT32_MAX) return false;
  if(k==Kind::Overdue && (!s.visit || s.overdue)) return false;
  if(k==Kind::CheckIn && s.visit) return false;
  if(k==Kind::CheckOut && !s.visit) return false;
  if(s.count>=CAPACITY || (!alert(k) && s.count>=CAPACITY-4)) return false;
  uint32_t id=s.next++;
  if(k==Kind::CheckIn) { s.visit=id; s.overdue=false; }
  if(alert(k)) {
    if(!s.incident) s.incident=id;
    if(k==Kind::SOS) s.sos=true;
  }
  if(k==Kind::Overdue) s.overdue=true;
  out=Event{id,s.visit,alert(k)?s.incident:0,now,k,Receipt::Pending,privacy};
  s.events[s.count++]=out;
  if(k==Kind::CheckOut) {s.visit=0; s.overdue=false;}
  return true;
}
inline void removeAt(State& s,size_t index) {
  for(size_t j=index+1;j<s.count;j++) s.events[j-1]=s.events[j];
  s.events[--s.count]=Event{};
}
inline bool transition(State& s,uint32_t id,Receipt desired) {
  for(size_t i=0;i<s.count;i++) {
    auto& e=s.events[i];
    if(e.id!=id) continue;
    if(desired==Receipt::Accepted && e.receipt==Receipt::Pending) {
      if(alert(e.kind)) e.receipt=desired;
      else removeAt(s,i);
      return true;
    }
    if(desired==Receipt::Acknowledged && alert(e.kind) && e.receipt==Receipt::Accepted) {
      removeAt(s,i); return true;
    }
    return false;
  }
  return false;
}
inline bool resolve(State& s) {
  if(!s.incident) return false;
  for(size_t i=0;i<s.count;i++) if(alert(s.events[i].kind)) return false;
  s.incident=0;s.sos=false;return true;
}
struct Input {
  bool raw=false, stable=false, fired=false;
  uint32_t change=0, down=0;
  void init(bool pressed,uint32_t now) {raw=stable=pressed;fired=pressed;change=down=now;}
  bool update(bool pressed,uint32_t now,uint32_t hold) {
    if(pressed!=raw){raw=pressed;change=now;}
    if(raw!=stable && now-change>=40) {
      stable=raw;
      if(stable){down=now;fired=false;}
    }
    if(raw && stable && !fired && now-down>=hold) {fired=true;return true;}
    return false;
  }
};
}
