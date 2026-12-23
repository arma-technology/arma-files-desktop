# ARMA Files Desktop

[English](README.md) | **Polski**

Menedżer plików dla Linuksa, który otwiera dokumenty PDF, rysunki CAD (DXF,
DWG), pliki tekstowe i arkusze **w sobie, w nowej karcie obok folderu** — tak jak
[ARMA Files](https://github.com/arma-technology/arma-files) na Androidzie.
To [KDE Dolphin](https://apps.kde.org/dolphin/) z przeglądarką PDF i CAD z ARMA
Files przeniesioną do C++/Qt: ten sam pomiar z przyciąganiem, to samo
rozpoznawanie skali, te same komentarze.

![Rysunek DXF w karcie, z warstwami w panelu bocznym](docs/screenshots/dxf-layers.png)

## Możliwości

**Pliki w kartach**
- dwuklik (albo Enter) otwiera PDF, rysunek DXF/DWG, obraz, plik tekstowy albo
  arkusz w nowej karcie tuż za folderem; *Wstecz* albo zamknięcie karty wraca do folderu
- panel boczny pokazuje miniatury stron, warstwy, komentarze albo spis treści
  tekstu, gdy otwarty jest plik, a przy folderach znów *Miejsca*
- *Shift*+dwuklik i *Otwórz za pomocą* otwierają zwykły program; *Otwórz
  w karcie* jest w menu kontekstowym każdego pliku, który przeglądarka pokaże
- *Ustawienia → Pliki w kartach*: PDF, obrazy, rysunki CAD, pliki tekstowe
  i arkusze osobno — w karcie albo w programie
- archiwa (ZIP, TAR…) otwierają się jak foldery, a pliki w nich też w kartach
  (tylko do odczytu)
- karty z plikami wracają po ponownym uruchomieniu; działania na ukrytym
  folderze (zaznacz wszystko, usuń, zmień nazwę…) są wyłączone w karcie z plikiem

**PDF** (strony rysuje PDFium — silnik Chrome i PdfRenderera z Androida)
- powiększenie do 1024× z ostrością: widoczna część jest rysowana jeszcze raz
  w rozdzielczości ekranu
- wyszukiwanie, także w napisach SHX z AutoCAD (słowa, które na stronie są
  tylko kreskami)
- warstwy (treść opcjonalna)
- komentarze: notatki, zakreślenia, zdjęcia przypięte do rysunku, odpowiedzi,
  oznaczenie *załatwione*, przenoszenie i usuwanie; pomiary można dodać jako
  linie wymiarowe; wszystko zapisuje się w pliku i czytają to inne programy PDF

**Rysunki CAD**
- DXF (tekstowy i binarny, R12–2018) czytany natywnie; DWG zamieniany przez
  [LibreDWG](https://www.gnu.org/software/libredwg/)
- bloki, wymiary, kreskowania ze wzorem, rodzaje i grubości linii, teksty,
  MTEXT, odnośniki; warstwy z filtrem; tło jasne, ciemne i czarno-białe
- *Edytuj* otwiera rysunek w ARMA CAD, jeśli jest zainstalowany

**Pliki tekstowe i techniczne**
- edycja w edytorze Kate (KTextEditor) wprost w karcie: numery wierszy,
  kolory, cofanie, szukanie i zamiana; *Zapisz* albo Ctrl+S zapisuje plik
- Markdown sformatowany, *Edytuj* przełącza na źródło; kod, konfiguracja
  i dane (JSON, YAML, XML, INI, TOML, logi, diffy…)
- kodowanie rozpoznawane i zachowywane — pliki z polskiego Windowsa (CP1250)
  czytają się i zapisują poprawnie
- spis w panelu bocznym: nagłówki Markdown, klasy i funkcje

**Arkusze i tabele**
- XLSX z zakładkami arkuszy, scalonymi komórkami, pogrubieniem, szerokościami
  kolumn i formatami liczb (daty, procenty, waluty); ukryte arkusze zostają
  ukryte
- CSV i TSV z rozpoznawanym separatorem (także `;` z polskiego Excela)
- zaznaczona komórka pokazuje pełną treść; wyszukiwanie we wszystkich arkuszach

**Pomiar** (PDF i CAD)
- przyciąganie do końców, przecięć, środków, środków okręgów i prostopadłych
- *Shift* w osi z *oś × linia* — odległość od ściany
- prowadnice równoległe albo prostopadłe do wskazanej linii
- skala z pliku (rzutnie AutoCAD), z tabelki („SKALA 1:50”), z listy albo przez
  kalibrację; w CAD jednostki rysunku

![Pomiar w osi do ściany](docs/screenshots/measuring.png)

![Komentarze w PDF: zakreślenie z odpowiedzią, oznaczone jako załatwione](docs/screenshots/pdf-comments.png)

## Instalacja

Wymagania: Debian 13 albo MX Linux 25 z KDE Plasma 6 (KDE Frameworks 6.9 lub
nowsze) i zależności do budowania Dolphina.

```bash
git clone https://github.com/arma-technology/arma-files-desktop.git
cd arma-files-desktop
scripts/install-local.sh
```

Skrypt instaluje zależności do budowania (pyta o `sudo`), buduje program do
`~/.local/arma-files-desktop`, buduje obok LibreDWG do rysunków DWG (pominięcie:
`--no-dwg`) i dodaje *ARMA Files Desktop* do menu. Dolphin z systemu zostaje
i nadal jest domyślnym menedżerem plików. Oba korzystają z ustawień Dolphina,
więc warto trzymać je w tej samej wersji (podstawa jest podana niżej).

## Związek z Dolphinem

Gałąź `main` to Dolphin **25.12.3** ze zmianami ARMA Files Desktop. Prawie cały
nowy kod jest w `src/sheet/` (PDF i CAD) i `src/textview/` (tekst i tabele),
reszta to drobne punkty zaczepienia
w kodzie kart i okna. Tłumaczenia tego projektu są w `po-arma/` i przy budowaniu
łączą się z tłumaczeniami Dolphina, więc `po/` zostaje takie, jak wydaje je KDE.
Przejście na nowszego Dolphina to nałożenie zmian na nowe wydanie; Dolphin 26.04
i nowsze wymagają KDE Frameworks 6.23.

Błędy ARMA Files Desktop zgłaszaj tutaj, nie do KDE.

## Uwagi i błędy

Zgłaszaj w [Issues](https://github.com/arma-technology/arma-files-desktop/issues),
po polsku albo po angielsku. Przy błędach przeglądarki najbardziej pomaga plik,
na którym występują — jeśli nie może być publiczny, wystarczy opis i wersja.

## Wsparcie

ARMA Files Desktop jest darmowy i otwarty. Jeśli Ci się przydaje, możesz
wesprzeć jego rozwój na [Ko-fi](https://ko-fi.com/armatechnology).

[![Wesprzyj ARMA Files na Ko-fi](https://img.shields.io/badge/Ko--fi-wesprzyj%20ARMA%20Files-FF5E5B?logo=ko-fi&logoColor=white)](https://ko-fi.com/armatechnology)

## Licencja

Copyright © ARMA (przeglądarka i zmiany), © The Dolphin Developers (Dolphin).

Ten program jest wolnym oprogramowaniem: możesz go rozpowszechniać i zmieniać
na warunkach [GNU Affero General Public License](https://www.gnu.org/licenses/agpl-3.0.html)
w wersji 3 albo (według uznania) dowolnej późniejszej. Jest rozpowszechniany bez
żadnej gwarancji.

Pliki zachowują własne licencje, podane w nagłówkach i w `LICENSES/`: Dolphin
jest na GPL-2.0-or-later (części na LGPL), nowe pliki tego projektu na
GPL-2.0-or-later. Program jako całość jest na AGPL, bo korzysta z biblioteki
[MuPDF](https://mupdf.com/) (AGPL-3.0) do warstw, komentarzy i linii strony.
Pozostałe składniki: PDFium przez Qt PDF (BSD-3-Clause, LGPL-3.0), LibreDWG
(GPL-3.0-or-later, uruchamiany jako osobny program).

*Dolphin* jest znakiem towarowym KDE e.V.; ARMA Files Desktop nie jest
tworzony ani firmowany przez KDE.
