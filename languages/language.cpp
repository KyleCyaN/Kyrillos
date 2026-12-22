#include "../languages/Language.h"
#include <stdio.h>
#include <windows.h>

#include "../languages/generated/ar_SA.json.h"
#include "../languages/generated/en_US.json.h"
#include "../languages/generated/es_ES.json.h"
#include "../languages/generated/fr_FR.json.h"
#include "../languages/generated/ja_JP.json.h"
#include "../languages/generated/ko_KR.json.h"
#include "../languages/generated/pt_BR.json.h"
#include "../languages/generated/ru_RU.json.h"
#include "../languages/generated/zh_CN_HT.json.h"
#include "../languages/generated/zh_CN_SP.json.h"

static Language *g_pInstance = nullptr;

Language &Language::Instance() {
  if (!g_pInstance) {
    void *mem = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(Language));
    if (mem)
      g_pInstance = static_cast<Language *>(mem);
  }
  return *g_pInstance;
}

// ── Simple JSON parser: reads {"key":"value",...} into a flat array of
// LangEntry ── Returns heap-allocated array of LangEntry; sets *pCount.
static LangEntry *ParseLangJson(const char *json, size_t len, int *pCount) {
  if (!json || !len) {
    *pCount = 0;
    return nullptr;
  }

  // First pass: count entries by counting '"' keys
  int cap = 0;
  const char *p = json;
  const char *end = json + len;
  while (p < end) {
    if (*p == '"') {
      p++;
      // skip string content
      while (p < end && *p != '"') {
        if (*p == '\\' && p + 1 < end)
          p++;
        p++;
      }
      if (p < end && *p == '"')
        cap++;
    }
    p++;
  }
  // Each entry has 2 strings (key + value), so divide by 2
  cap = cap / 2;
  if (cap < 1) {
    *pCount = 0;
    return nullptr;
  }

  LangEntry *entries = (LangEntry *)HeapAlloc(
      GetProcessHeap(), HEAP_ZERO_MEMORY, cap * sizeof(LangEntry));
  if (!entries) {
    *pCount = 0;
    return nullptr;
  }

  int count = 0;
  p = json;

  while (p < end && count < cap) {
    // Find opening '{' or next '"'
    while (p < end && *p != '"')
      p++;
    if (p >= end)
      break;

    // Read key (handling escaped chars)
    p++; // skip '"'
    const char *keyStart = p;
    while (p < end && *p != '"') {
      if (*p == '\\' && p + 1 < end)
        p++; // skip escaped char
      p++;
    }
    size_t keyLen = (size_t)(p - keyStart);
    if (p >= end)
      break;

    // De-escape key: copy keyStart..p to decompressedKey, translating \X → X
    char deKey[256];
    size_t dk = 0;
    for (const char *r = keyStart; r < p && dk < sizeof(deKey) - 1; r++) {
      if (*r == '\\' && r + 1 < p) {
        r++;
        switch (*r) {
        case 'n':
          deKey[dk++] = '\n';
          break;
        case 't':
          deKey[dk++] = '\t';
          break;
        case 'r':
          deKey[dk++] = '\r';
          break;
        case '\\':
          deKey[dk++] = '\\';
          break;
        case '"':
          deKey[dk++] = '"';
          break;
        default:
          deKey[dk++] = *r;
          break;
        }
      } else {
        deKey[dk++] = *r;
      }
    }
    deKey[dk] = '\0';
    p++; // skip closing '"'

    // Find ':'
    while (p < end && *p != ':')
      p++;
    if (p >= end)
      break;
    p++; // skip ':'

    // Find opening '"' for value
    while (p < end && *p != '"')
      p++;
    if (p >= end)
      break;
    p++; // skip '"'

    // Read value (handling escaped chars)
    const char *valStart = p;
    while (p < end && *p != '"') {
      if (*p == '\\' && p + 1 < end)
        p++; // skip escaped char
      p++;
    }
    size_t valLen = (size_t)(p - valStart);
    if (p >= end)
      break;

    // De-escape value
    char deVal[2048];
    size_t dv = 0;
    for (const char *r = valStart; r < p && dv < sizeof(deVal) - 1; r++) {
      if (*r == '\\' && r + 1 < p) {
        r++;
        switch (*r) {
        case 'n':
          deVal[dv++] = '\n';
          break;
        case 't':
          deVal[dv++] = '\t';
          break;
        case 'r':
          deVal[dv++] = '\r';
          break;
        case '\\':
          deVal[dv++] = '\\';
          break;
        case '"':
          deVal[dv++] = '"';
          break;
        default:
          deVal[dv++] = *r;
          break;
        }
      } else {
        deVal[dv++] = *r;
      }
    }
    deVal[dv] = '\0';
    p++; // skip closing '"'

    // Allocate key and value strings (use escape-processed versions)
    size_t finalKeyLen = strlen(deKey);
    size_t finalValLen = strlen(deVal);
    char *key = (char *)HeapAlloc(GetProcessHeap(), 0, finalKeyLen + 1);
    char *val = (char *)HeapAlloc(GetProcessHeap(), 0, finalValLen + 1);
    if (!key || !val) {
      if (key)
        HeapFree(GetProcessHeap(), 0, key);
      if (val)
        HeapFree(GetProcessHeap(), 0, val);
      break;
    }
    memcpy(key, deKey, finalKeyLen + 1);
    memcpy(val, deVal, finalValLen + 1);

    entries[count].key = key;
    entries[count].value = val;
    count++;
  }

  *pCount = count;
  return entries;
}

static void FreeLangEntries(LangEntry *entries, int count) {
  if (!entries)
    return;
  for (int i = 0; i < count; i++) {
    if (entries[i].key)
      HeapFree(GetProcessHeap(), 0, (void *)entries[i].key);
    if (entries[i].value)
      HeapFree(GetProcessHeap(), 0, (void *)entries[i].value);
  }
  HeapFree(GetProcessHeap(), 0, entries);
}

const char *Language::DetectSystemLanguage() {
  wchar_t localeName[LOCALE_NAME_MAX_LENGTH] = {};
  if (!GetUserDefaultLocaleName(localeName, LOCALE_NAME_MAX_LENGTH))
    return "en_US";

  char lang2[3] = {};
  WideCharToMultiByte(CP_UTF8, 0, localeName, 2, lang2, 2, nullptr, nullptr);

  if (strcmp(lang2, "zh") == 0) {
    wchar_t regionPart[16] = {};
    if (const wchar_t *dash = wcschr(localeName, L'-')) {
      wcscpy_s(regionPart, dash + 1);
      if (_wcsicmp(regionPart, L"Hant") == 0 ||
          _wcsicmp(regionPart, L"TW") == 0 ||
          _wcsicmp(regionPart, L"HK") == 0 || _wcsicmp(regionPart, L"MO") == 0)
        return "zh_CN_HT";
      if (_wcsicmp(regionPart, L"Hans") == 0 ||
          _wcsicmp(regionPart, L"CN") == 0 || _wcsicmp(regionPart, L"SG") == 0)
        return "zh_CN_SP";
    }
    return "zh_CN_SP";
  }

  if (strcmp(lang2, "en") == 0)
    return "en_US";
  if (strcmp(lang2, "ja") == 0)
    return "ja_JP";
  if (strcmp(lang2, "ru") == 0)
    return "ru_RU";
  if (strcmp(lang2, "fr") == 0)
    return "fr_FR";
  if (strcmp(lang2, "es") == 0)
    return "es_ES";
  if (strcmp(lang2, "pt") == 0)
    return "pt_BR";
  if (strcmp(lang2, "ko") == 0)
    return "ko_KR";
  if (strcmp(lang2, "ar") == 0)
    return "ar_SA";

  return "en_US";
}

bool Language::Load(const char *langCode) {
  // Free previous entries
  if (m_entries) {
    FreeLangEntries((LangEntry *)m_entries, m_entryCount);
    m_entries = nullptr;
    m_entryCount = 0;
  }

  strncpy_s(m_currentLang, sizeof(m_currentLang), langCode ? langCode : "en_US",
            _TRUNCATE);

  const char *rawJson = nullptr;
  size_t rawLen = 0;

  if (strcmp(langCode, "zh_CN_SP") == 0) {
    rawJson = zh_CN_SP_JSON;
    rawLen = sizeof(zh_CN_SP_JSON) - 1;
  } else if (strcmp(langCode, "zh_CN_HT") == 0) {
    rawJson = zh_CN_HT_JSON;
    rawLen = sizeof(zh_CN_HT_JSON) - 1;
  } else if (strcmp(langCode, "en_US") == 0) {
    rawJson = en_US_JSON;
    rawLen = sizeof(en_US_JSON) - 1;
  } else if (strcmp(langCode, "ja_JP") == 0) {
    rawJson = ja_JP_JSON;
    rawLen = sizeof(ja_JP_JSON) - 1;
  } else if (strcmp(langCode, "ru_RU") == 0) {
    rawJson = ru_RU_JSON;
    rawLen = sizeof(ru_RU_JSON) - 1;
  } else if (strcmp(langCode, "fr_FR") == 0) {
    rawJson = fr_FR_JSON;
    rawLen = sizeof(fr_FR_JSON) - 1;
  } else if (strcmp(langCode, "es_ES") == 0) {
    rawJson = es_ES_JSON;
    rawLen = sizeof(es_ES_JSON) - 1;
  } else if (strcmp(langCode, "pt_BR") == 0) {
    rawJson = pt_BR_JSON;
    rawLen = sizeof(pt_BR_JSON) - 1;
  } else if (strcmp(langCode, "ko_KR") == 0) {
    rawJson = ko_KR_JSON;
    rawLen = sizeof(ko_KR_JSON) - 1;
  } else if (strcmp(langCode, "ar_SA") == 0) {
    rawJson = ar_SA_JSON;
    rawLen = sizeof(ar_SA_JSON) - 1;
  } else {
    if (strcmp(langCode, "en_US") != 0)
      return Load("en_US");
    return false;
  }

  if (!rawJson || !rawLen) {
    if (strcmp(langCode, "en_US") != 0)
      return Load("en_US");
    return false;
  }

  int count = 0;
  LangEntry *parsed = ParseLangJson(rawJson, rawLen, &count);
  if (!parsed || count == 0) {
    if (strcmp(langCode, "en_US") != 0)
      return Load("en_US");
    return false;
  }

  m_entries = parsed;
  m_entryCount = count;
  return true;
}

const char *Language::Get(const char *key) const {
  if (!m_entries || !key) {
    static char fallbackBuf[256];
    sprintf_s(fallbackBuf, "[MISSING:%s]", key ? key : "null");
    return fallbackBuf;
  }

  // Linear search — typically <200 entries, perfectly fine
  for (int i = 0; i < m_entryCount; i++) {
    if (strcmp(m_entries[i].key, key) == 0)
      return m_entries[i].value;
  }

  static char fallbackBuf[256];
  sprintf_s(fallbackBuf, "[MISSING:%s]", key);
  return fallbackBuf;
}