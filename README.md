<p align="center">
  <img src="resources/printypo.png" width="96" height="96" alt="">
</p>

<h1 align="center">Printypo</h1>

<p align="center">
  <a href="https://github.com/sprytnyk/printypo/releases/latest"><img src="https://img.shields.io/github/v/release/sprytnyk/printypo?label=release" alt="Latest release"></a>
  <a href="#install"><img src="https://img.shields.io/badge/platform-Linux_x64_%26_ARM64-blue" alt="Platform: Linux x64 and ARM64"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-blue" alt="License: MIT"></a>
  <img src="https://img.shields.io/badge/made_in-Ukraine-ffd700.svg?labelColor=0057b7" alt="Made in Ukraine">
  <a href="https://codecov.io/gh/sprytnyk/printypo"><img src="https://codecov.io/gh/sprytnyk/printypo/branch/master/graph/badge.svg" alt="Linux test coverage"></a>
  <img src="https://img.shields.io/badge/AI-assisted-orange" alt="AI-assisted">
</p>

Arrange photos on a page, print them on Linux or save them as a PDF.

![Printypo showing Kachanivka Palace on 10 × 15 cm paper with a 5 mm margin on all sides](assets/screenshot.jpg)

Photo by [Vladyslav Krylasov on Unsplash](https://unsplash.com/photos/kachanivka-palace-with-domed-roof-Plvv-rdsyuM).

## Install

Download the [latest release](https://github.com/sprytnyk/printypo/releases/latest)
for your processor (`x86_64` or `aarch64`). Extract the archive and open the
AppImage. The first launch adds Printypo to your applications menu.

If FUSE is unavailable, run the AppImage with `--appimage-extract-and-run`.

## Using Printypo

Drag photos onto the page or use **Open With > Printypo** in your file
manager. Selected JPEGs and PNGs share a page. Each `.ppj` project opens in
its own window.

| To print | Choose |
|---|---|
| Several photos on one sheet | **Templates** |
| Multiple copies of one photo | **Photo > Duplicate…** |
| One photo per page in a new project | **File > Add as batch** |

Use one paper size per print job or PDF. You can export a PDF without a
printer.

Projects link to the original photos. If you open a portable copy and use
**Save project as** to create `layout.ppj`, Printypo copies the bundled
photos into `layout.ppj.files`. Keep that directory with the project.

To share a project, choose **File > Save portable copy** and send the
`.ppj` file with its `.ppj.files` directory. Use a new name so the
directory doesn't include photos you removed.

## Build and test

Install the dependencies on Ubuntu 24.04 or Linux Mint 22.

```sh
sudo apt install make cmake ninja-build g++ python3 qt6-base-dev \
  qt6-tools-dev-tools qt6-l10n-tools libxkbcommon-dev liblcms2-dev \
  libcups2-dev zlib1g-dev poppler-utils librsvg2-bin
```

Use `make run` to open Printypo. The tests run without a printer.

```sh
cmake --preset dev
cmake --build --preset dev
python3 tests/fixtures/make_print_sample.py /tmp/printypo-test-photo.png
PRINTYPO_TEST_PHOTO=/tmp/printypo-test-photo.png ctest --preset dev
```

Run `build/dev/printypo --version` to see what you built. A clean checkout
of `v2.0.0` reports `2.0.0`. Later builds include the commit count and short
hash. Changes to tracked files add `-dirty`. Without a release tag, the
version is `dev` with the short hash if available.

### AppImage

Install `qt6-wayland`, `qt6-xdgdesktopportal-platformtheme`, `curl` and `file`.
Run `make appimage` to build the AppImage and its `.tar.gz` archive in
`build/release/`. The packaging script downloads and verifies the AppImage tools.

## License

[MIT](LICENSE)
