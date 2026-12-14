# Test fixtures

The colour and print tests use a generated 3072 × 4096 PNG with the
`display-p3.icc` profile.

```sh
python3 tests/fixtures/make_print_sample.py /tmp/printypo-test-photo.png
PRINTYPO_TEST_PHOTO=/tmp/printypo-test-photo.png ctest --preset dev
```

Set `PRINTYPO_TEST_PHOTO` to use another image with the same dimensions and
profile. The tests create their other image fixtures in temporary directories.
