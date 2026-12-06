// Parser robusto del messaggio LoRa. Sostituisce il parsing a posizioni fisse del gateway.
// Formati accettati (il secondo e' quello vecchio, solo temperatura):
//   [{"3":[24.7,51.6],"route":1}][dest1,next1]
//   [{"3":[24.7],"route":1}][dest1,next1]
// Nessuna dipendenza da Arduino: solo <stdlib.h>, <string.h>, <math.h> (testabile su PC).
#pragma once
#include <stdlib.h>
#include <string.h>
#include <math.h>

struct LoraMsg {
  int nodeId;      // nodo che ha misurato
  float temp;      // °C
  float hum;       // % (NAN se il messaggio non la contiene)
  int route;       // next hop usato dal sender verso il nodo 1
  int dest;        // destinazione del routing (sempre 1)
  int nextHop;     // next hop verso il nodo 1
};

static inline bool lm_expect(const char *&p, const char *lit) {
  size_t n = strlen(lit);
  if (strncmp(p, lit, n) != 0) return false;
  p += n;
  return true;
}

static inline bool lm_number(const char *&p, float &out) {
  char *e = NULL;
  float v = strtof(p, &e);
  if (e == p) return false;
  out = v;
  p = e;
  return true;
}

static inline bool lm_int(const char *&p, int &out) {
  char *e = NULL;
  long v = strtol(p, &e, 10);
  if (e == p) return false;
  out = (int)v;
  p = e;
  return true;
}

static inline bool parseLoraMessage(const char *s, LoraMsg &m) {
  const char *p = s;
  m.hum = NAN;
  float tmp;
  if (!lm_expect(p, "[{\"")) return false;
  if (!lm_int(p, m.nodeId)) return false;
  if (!lm_expect(p, "\":[")) return false;
  if (!lm_number(p, m.temp)) return false;
  if (*p == ',') {
    p++;
    if (!lm_number(p, tmp)) return false;
    m.hum = tmp;
  }
  if (!lm_expect(p, "],\"route\":")) return false;
  if (!lm_int(p, m.route)) return false;
  if (!lm_expect(p, "}][dest")) return false;
  if (!lm_int(p, m.dest)) return false;
  if (!lm_expect(p, ",next")) return false;
  if (!lm_int(p, m.nextHop)) return false;
  if (!lm_expect(p, "]")) return false;
  if (m.nodeId < 1 || m.nodeId > 10) return false;
  if (isnan(m.temp) || m.temp < -50.0f || m.temp > 100.0f) return false;
  if (!isnan(m.hum) && (m.hum < 0.0f || m.hum > 100.0f)) return false;
  return true;
}
