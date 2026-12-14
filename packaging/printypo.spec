Name:           printypo
Version:        1.2.2
Release:        1%{?dist}
Summary:        Simple local photo printing
License:        MIT
URL:            https://github.com/sprytnyk/printypo
Source0:        %{printypo_source}
BuildRequires:  cmake
BuildRequires:  ninja-build
BuildRequires:  gcc-c++
BuildRequires:  qt6-qtbase-devel
BuildRequires:  qt6-linguist
BuildRequires:  lcms2-devel
BuildRequires:  cups-devel
BuildRequires:  zlib-devel
Requires:       qt6-qtbase
Requires:       ca-certificates
Requires:       lcms2
Requires:       cups-libs
Requires:       zlib

%description
A local desktop application for arranging photos on paper, cropping them and
printing them. It uses the existing CUPS queues and installs no driver.

%description -l hu
Helyi asztali alkalmazás fotók papírra rendezéséhez, kivágásához és
nyomtatásához. A meglévő CUPS-sorokat használja, nem telepít drivert.

%description -l de
Fotos anordnen, zuschneiden und auf Papier drucken.

%description -l es
Ordena, recorta e imprime fotos en papel.

%description -l fr
Disposez, recadrez et imprimez vos photos sur papier.

%description -l hi
फ़ोटो को कागज़ पर सजाएँ, काटें और प्रिंट करें।

%description -l it
Disponi, ritaglia e stampa le foto su carta.

%description -l ja
写真を並べて切り抜き、紙に印刷します。

%description -l pt
Organize, recorte e imprima fotos em papel.

%description -l uk
Розміщуйте, обрізайте й друкуйте фотографії на папері.

%description -l zh_CN
把照片排版、裁剪并打印到纸上。

%prep
rm -rf %{_builddir}/printypo-build
mkdir -p %{_builddir}/printypo-build
for item in CMakeLists.txt CMakePresets.json LICENSE src tests resources; do
  cp -a %{printypo_source}/$item %{_builddir}/printypo-build/
done

%build
cd %{_builddir}/printypo-build
%cmake -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
%cmake_build

%install
cd %{_builddir}/printypo-build
install -D -m 0755 %{_vpath_builddir}/printypo %{buildroot}%{_bindir}/printypo
install -D -m 0644 resources/printypo.desktop %{buildroot}%{_datadir}/applications/printypo.desktop
install -D -m 0644 resources/printypo-3d.svg %{buildroot}%{_datadir}/icons/hicolor/scalable/apps/printypo.svg
install -D -m 0644 resources/printypo-32.png %{buildroot}%{_datadir}/icons/hicolor/32x32/apps/printypo.png
install -D -m 0644 resources/printypo-256.png %{buildroot}%{_datadir}/icons/hicolor/256x256/apps/printypo.png
install -D -m 0644 LICENSE %{buildroot}%{_licensedir}/%{name}/LICENSE
install -D -m 0644 resources/menu-icons/LICENSE.txt %{buildroot}%{_licensedir}/%{name}/phosphor-icons.txt

%files
%license %{_licensedir}/%{name}/LICENSE
%license %{_licensedir}/%{name}/phosphor-icons.txt
%{_bindir}/printypo
%{_datadir}/applications/printypo.desktop
%{_datadir}/icons/hicolor/scalable/apps/printypo.svg
%{_datadir}/icons/hicolor/32x32/apps/printypo.png
%{_datadir}/icons/hicolor/256x256/apps/printypo.png

%changelog
* Wed Nov 04 2026 Laszlo Toth <lavx@lavx.hu> - 1.2.2-1
- Debian and Arch Linux packaging, plus an ARM64 build
- The RPM ships a 256px hicolor PNG alongside the scalable SVG, like the other formats
- The application icon adopts the striped mark the website uses, so the About dialog, the window and the desktop entry all match the site's brand
- The window title uses a plain hyphen
- Dropped the em dash from a Russian translation string

* Tue Nov 03 2026 Laszlo Toth <lavx@lavx.hu> - 1.2.1-1
- Font pickers are closed lists instead of free text fields
- An unknown font stored in a project is kept instead of replaced

* Tue Nov 03 2026 Laszlo Toth <lavx@lavx.hu> - 1.2.0-1
- Page background: solid colour, gradient or picture, with opacity
- Stickers: twelve built-in shapes plus import, with a shared layer order
- Text: multi-line captions with font, colour, alignment and rotation
- Photo library keeps removed photos as unused and draggable
- Crop handles work in crop mode; the clipped badge is gone

* Mon Nov 02 2026 Laszlo Toth <lavx@lavx.hu> - 1.1.0-1
- 120 photo effects with a preview browser
- Slot-based layouts with borders, empty sections and drop targets
- Batch portrait sheets, auto align and distribute, cut guides
- Faster canvas: cached composition and background rendering

* Fri Oct 30 2026 Laszlo Toth <lavx@lavx.hu> - 1.0.1-1
- Correctness, security and durability fixes from the code review
- Print resolution follows the CUPS queue up to 1200 ppi
- Borderless placement centred and applied to exported PDFs

* Fri Oct 30 2026 Laszlo Toth <lavx@lavx.hu> - 1.0.0-1
- First public build
