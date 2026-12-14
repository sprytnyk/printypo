# Test fixtures

`display-p3.icc` supplies the profile for a generated 3072 x 4096 PNG for the colour and print acceptance tests.

```sh
python3 tests/fixtures/make_print_sample.py /tmp/photoprint-test-photo.png
PHOTOPRINT_TEST_PHOTO=/tmp/photoprint-test-photo.png ctest --preset dev
```

Set `PHOTOPRINT_TEST_PHOTO` to use another image with the same dimensions and
profile. The tests create their other image fixtures in temporary directories.
