# Napisy GUI: msgid po polsku (interfejs jest po polsku), a katalog pl.po
# daje polską odmianę liczebników (3 formy; bez katalogu ngettext zna 2).
# xgettext czyta źródła jako UTF-8 — polskie znaki w msgid.
i18n = import('i18n')
# po_targets[0]: pliki .mo (build/po/<język>/LC_MESSAGES) — od nich zależy test ui-text.
po_targets = i18n.gettext(
  'apollon',
  preset: 'glib',
  args: ['--from-code=UTF-8'],
)
