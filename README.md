<p align="center">
  <img src="resources/printypo.png" width="96" height="96" alt="">
</p>

<h1 align="center">Printypo</h1>

Printypo lets you arrange photos on paper, print them on Linux, and save pages
as a PDF.

![Printypo fitting a photo of a weathered window to 10 × 15 cm paper with a 5 mm margin](assets/screenshot.jpg)

View the [original photo on Unsplash](https://unsplash.com/photos/weathered-window-on-white-wall-z38v4D-iWt0).

## Using Printypo

Click **Add photos** or drag photos onto the page. Select a photo and use
**Fit to page** to keep the whole image visible or **Fill page** to cover the
sheet up to the margin.

Press Delete on a selected photo to take it off the page and keep it in the
sidebar. To remove it from the library, select it in the sidebar and press
Delete.

Drag a corner to resize a photo on the page. To keep its size and position
fixed, click **Adjust crop**. Drag the photo or use the arrow keys to move it
inside the green outline. Scroll or use **Photo zoom** to zoom in or out.
Use **Photo rotation** to turn the photo, then click **Done**.

### Arranging photos

Click **Templates** below **Add photos** to choose a layout for the current
page. Select a photo in a cell to use **Fit in cell** or **Fill cell**. The
**Page** tab lets you adjust the outer margin, gaps and cut guides. Choose
**Dissolve layout** to remove the cells and leave the photos in place.

On a page without a layout, you can move photos into place in two ways.

- If the page has **one photo**, select it and click **Photo > Centre on page**.
  Its size and crop stay the same.
- For **two or more photos**, open **Page > Arrange photos…**. Choose **Into a grid**
  to set the columns, margin and gap. The grid crops photos to fill their cells
  by default. Turn on **Show the whole photo** to clear existing crops. Choose
  **Equalise gaps** to space photos evenly in a row or column without resizing them.

Choose **Insert > Add text** to add a caption. Drag it to move it or
double-click to edit it. **Text outline** is off by default. Turn it on to
add a thin edge to the letters.

### Batches and copies

For one page per photo, choose **File > Add as batch** or press **Ctrl+B**.
Select your photos and paper size, then preview them with **5 mm border** or
**Borderless** where available. Creating the batch starts a new project.
Printypo sorts the photos by filename, rotates them to match the paper and
crops them to fill the chosen layout.

For several copies of one photo on a sheet, select it and click
**Photo > Duplicate…**. Choose the copy size, gap and minimum margin. Enter
a count or select **As many as fit**. You can replace the photos on the
current page or put the copies on new pages.

### Printing and PDF export

Choose a printer, paper size and orientation at the top of the window. Press
**Ctrl+R** or click the refresh button to update the printer list. Choose
**Automatic** to match each blank page to its first photo. If you mix portrait
and landscape pages, the PDF keeps each page's orientation. When printing,
Printypo rotates pages to match the first sheet.

The paper list follows the selected printer. Choose **10 × 15 cm** for a
100 × 150 mm sheet or **4 × 6 in** for a 101.6 × 152.4 mm sheet. Printypo lays
out the page at the size you choose. Both can use the driver's **4 × 6 in** mode.

Open **Print settings** to choose paper type, borderless printing, quality and
colour. Use **File > Printer presets** to save and reuse your settings.

Use the same paper size for all pages in a print job or PDF. Printypo
cannot mix bordered and borderless pages in one print job.

For IPP-over-USB printers, refresh the list after connecting the printer so
Printypo can check which paper sizes and types support borderless printing.
The shaded edges on the canvas show where the printer cannot print. If a
photo or text reaches those edges, Printypo asks before printing. The page
stays at its original size.

Use **Save PDF…** beside **Print** to export all pages. You can export without
selecting a printer or changing **Borderless printing**. The PDF keeps the
project's paper size.

Use **Ctrl+E** to export all pages or **Ctrl+Shift+E** to export the current
page. If you set **Cut guides** to **Print**, the guides appear on paper and
in the PDF.

### Projects and preferences

**File > Save project** saves the layout, print settings and links to the
original photos in a `.ppj` file. To move a project to another computer,
choose **File > Save portable copy**. Keep the `.ppj` file and its
`.ppj.files` folder together.

**Ctrl+Z** and **Ctrl+Shift+Z** undo and redo page edits with the current
print settings. See **Help > Keyboard shortcuts** for more shortcuts.

The app starts in English. **Alt+F** opens **File** in the English interface.
Choose another language under **File > Language**. **Help > About** checks
GitHub for a new release when you open it.

Printypo stores preferences in `~/.config/sprytnyk.dev/Printypo/settings.ini`.
If `XDG_CONFIG_HOME` is set, Printypo uses it in place of `~/.config`.

## Install

Linux x86-64 releases include DEB packages for Debian and Ubuntu, an RPM for
Fedora, and an AppImage. Install the package for your distribution or make the
AppImage executable and run it. The AppImage also runs with
`--appimage-extract-and-run` when FUSE is unavailable.

## Build

Printypo uses C++20, Qt 6.4 or newer, LittleCMS2, CUPS, and zlib. The build uses
Qt Linguist for translations. The tests use Python 3 to generate a sample
photo and Poppler command-line tools to check PDFs.

On Ubuntu 24.04 or Linux Mint 22, run the following command to install the
build and test dependencies.

```sh
sudo apt install make cmake ninja-build g++ python3 qt6-base-dev \
  qt6-tools-dev-tools qt6-l10n-tools libxkbcommon-dev liblcms2-dev \
  libcups2-dev zlib1g-dev poppler-utils librsvg2-bin
```

From the checkout, build and open Printypo.

```sh
make run
```

The first run sets up `build/dev`. The command builds the app in the same
directory as the test suite. The `release` preset builds the app with tests
disabled. The scripts in `packaging/` build the DEB and AppImage.
`packaging/printypo.spec` builds the Fedora RPM.

Run `make clean` from the checkout to remove `build/`, `Testing/`, and
`debian/.debhelper/`. `make -n clean` prints the command.

## Tests

```sh
cmake --preset dev
cmake --build --preset dev
python3 tests/fixtures/make_print_sample.py /tmp/printypo-test-photo.png
PRINTYPO_TEST_PHOTO=/tmp/printypo-test-photo.png ctest --preset dev
```

The test suite covers layout, projects, rendering, PDF export, translations
and printer options. CI creates the sample before running the suite. Tests do
not send a job to a printer.

CI runs the tests in a Fedora 44 container using Fedora's Qt packages.
The development test preset runs up to four test programs at a time.

## Pre-commit checks

Install `pre-commit` and `clang-format`, then run `pre-commit install` in the
checkout. The hook formats the C++ files in each commit with `.clang-format`.

Before a release, install `clang-tidy` and check the C++ source and test files.

```sh
cmake --preset dev
cmake --build --preset dev
pre-commit run clang-tidy --hook-stage manual --all-files
```

## Releases

Match the versions in `CMakeLists.txt`, `debian/changelog` and
`packaging/printypo.spec` to the signed `vX.Y.Z` tag. Pushing the tag starts
the **Release packages** workflow. It runs the test suite, builds and starts
each package, and collects the four packages and `SHA256SUMS` in the
`printypo-release` artifact.

After the tagged run passes, download the artifact into an empty directory.
Verify the packages and sign the checksums on the machine that holds the
release key.

```sh
gh run download RUN_ID -n printypo-release -D build/release-vX.Y.Z
cd build/release-vX.Y.Z
sha256sum --strict -c SHA256SUMS &&
  gpg --local-user 0xC00C0F0D647BD3C6 --armor --detach-sign SHA256SUMS &&
  gpg --verify SHA256SUMS.asc SHA256SUMS
```

Publish the four packages, `SHA256SUMS` and `SHA256SUMS.asc` together.

```sh
gh release create vX.Y.Z --verify-tag --title 'Printypo X.Y.Z' --generate-notes \
  ./*.deb ./*.rpm ./*.AppImage SHA256SUMS SHA256SUMS.asc
```

## License

See [LICENSE](LICENSE) for the MIT license and copyright notices.
