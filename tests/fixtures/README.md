# Test fixtures

`display-p3.icc` supplies the profile for a generated 3072 x 4096 PNG for the colour and print acceptance tests.

```sh
python3 tests/fixtures/make_print_sample.py /tmp/printypo-test-photo.png
PRINTYPO_TEST_PHOTO=/tmp/printypo-test-photo.png ctest --preset dev
```

Set `PRINTYPO_TEST_PHOTO` to use another image with the same dimensions and
profile. The tests create their other image fixtures in temporary directories.
