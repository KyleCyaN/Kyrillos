#pragma once


#define LOC(key) Language::Instance().Get(key)

struct LangEntry {
  const char *key;
  const char *value;
};

class Language {
public:
  static Language &Instance();
  static const char *DetectSystemLanguage();
  bool Load(const char *langCode);
  const char *Get(const char *key) const;
  const char *GetCurrentLanguage() const { return m_currentLang; }

private:
  Language() = default;

  char m_currentLang[12];
  const LangEntry *m_entries;
  int m_entryCount;
};