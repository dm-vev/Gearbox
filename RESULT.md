# E72 Calendar, Contacts, Email and SMS

Branch `e72-pixel-pim-mail` · baseline `471bd91` · host-debug ASan and UBSan

Mean absolute error fell from 50.832632 to 21.465207 across ten equally sized screens, a 57.77% reduction. Every screen improved on MAE. EmailInbox has the largest remaining error at 41.167821. The frames are not pixel-identical. Gearbox fonts, generated icons, the contact avatar, status indicators, sample content and the number of messages per date differ from the Nokia screenshots.

## What changed

- Calendar uses the 21–218 content area, 34 px hour grid, expanded weekday, 300×52 event popup, 22 px agenda rows and six-week month grid. W, A, M and D select week, agenda, month with event sidebar and day. Enter retains the event detail form. Weekday keys and dated VFS events are supported.
- Contacts uses 307×30 selectable rows at x=2, a 50×51 avatar at x=262, and a full-width search strip at y=189. The avatar uses the bundled Contacts artwork. Search, contact editing and storage callbacks remain in use.
- Email uses the existing inbox, draft, outbox and live persistence paths. F opens the folder selector. C opens compose. Right accepts a recipient suggested from the current inbox model. Each date group has one 23 px header and 46 px per message.
- Messaging and Email share the mail entry point. From the inbox, S or Options → New message opens the local SMS editor. Tab changes fields and Back returns. The SMS buffers are separate from live mail. No SMS delivery service is present.
- The four requested source files use private layout and rendering headers to stay under the repository line cap. The capture driver and comparison script are host-only.

## Full-frame measurements

The P6 files are 320×240 RGB888 under `/tmp/e72_diff_pim/before/` and `/tmp/e72_diff_pim/after/`, named `<Screen>.ppm`. The same synthetic shell inputs ran on both versions. On the baseline the agenda and month commands leave Day visible, F leaves the inbox visible, and the SMS sequence operates on the old mail UI. These baseline rows quantify the former behavior. The shared calendar fixture loads one 10:00–10:30 appointment through an in-memory PIM storage port.

Each row compares a render to its original JPEG decoded as RGB with Pillow 13.0.0. All 230,400 bytes contribute, including text and chrome. MAE is mean absolute channel error, RMSE is root mean squared channel error, and PSNR uses peak 255. Δ ≤ 8 requires all three absolute channel differences to be at most 8. Exact RGB565 compares the high 5, 6 and 5 channel bits per pixel. Percentages use all 76,800 pixels. SHA-256 covers the rendered RGB888 payload without its PPM header. File hashes including headers and all PNGs are in `/tmp/e72_diff_pim/SHA256SUMS`. An independent byte pass checked every metric, hash and panel.

| Screen | Render | MAE | RMSE | PSNR dB | Δ ≤ 8 % | Exact RGB565 % | RGB888 SHA-256 |
|---|---|---:|---:|---:|---:|---:|---|
| CalendarAgenda | before | 34.941289 | 65.066760 | 11.863620 | 20.419271 | 1.411458 | `5787ec6a799617529864e7968faefdb084d2e8edeba69ae8488281e8a22beae1` |
| CalendarAgenda | after | 10.530104 | 33.901333 | 17.526468 | 80.835938 | 12.548177 | `1b032727045af7483d149b6d316d18560a58adfc4cfe117c36f01e65a9f7db8e` |
| CalendarDay | before | 49.719800 | 86.646731 | 9.375760 | 40.565104 | 6.473958 | `5787ec6a799617529864e7968faefdb084d2e8edeba69ae8488281e8a22beae1` |
| CalendarDay | after | 13.673108 | 39.669620 | 16.161643 | 70.184896 | 58.559896 | `b9a64bb69634151e788f353067b4628e414f36bf8c0e4f95523211c15d3d1ca4` |
| CalendarWeek | before | 70.829714 | 104.145914 | 7.777959 | 26.946615 | 5.381510 | `e813d577ef768ff2388e6380656115b4c14aae1a7eb46da0c085b564e781d635` |
| CalendarWeek | after | 22.559084 | 50.188876 | 14.118654 | 59.751302 | 35.432292 | `4e78b9d6e09366ded4aa9ed89d7f37398dff878d726ba08a95799301f22d5cdb` |
| CalendarEvent | before | 44.828746 | 82.163607 | 9.837214 | 37.376302 | 2.434896 | `5787ec6a799617529864e7968faefdb084d2e8edeba69ae8488281e8a22beae1` |
| CalendarEvent | after | 19.821020 | 53.889581 | 13.500708 | 70.761719 | 57.088542 | `be4d236b4ef65ce6879ecf1b51add8cf57d9eeb162849abb6e8e5db640643adc` |
| Contacts | before | 31.244536 | 65.193734 | 11.846687 | 59.050781 | 25.509115 | `a69638923d3ae27420b53fe820919a5bbc5c1d47a710b1bd7e3d3137b344a726` |
| Contacts | after | 19.790690 | 49.547836 | 14.230310 | 67.792969 | 30.643229 | `d245be25704955aba9ff3a65482d180eb85d6c64fb4b02909279413ec57ecc83` |
| ContactsFiltered | before | 25.890056 | 59.097596 | 12.699407 | 64.871094 | 28.778646 | `6862efb85f7bff9f7a9d60b4185edfab012cb0bf6f2cc3166e4be3773b78938b` |
| ContactsFiltered | after | 17.247656 | 45.686860 | 14.934977 | 70.839844 | 32.153646 | `15cbf2df96b1fc989c5c2e04954e61ef643ee83cf84a6cfbedfd9f195796e49c` |
| EmailInbox | before | 56.393720 | 95.235250 | 8.554849 | 28.985677 | 12.942708 | `35f8153e56bc8f68f6f9764434cfcf2622755206090f4283a34ab69a0ead9e0e` |
| EmailInbox | after | 41.167821 | 77.599469 | 10.333629 | 33.519531 | 16.010417 | `6c329fcbce5efb0b4b9d25ff1f263a269fa1f60ee24aa4ed59db879b009add60` |
| EmailFolders | before | 50.464219 | 87.827021 | 9.258241 | 31.959635 | 16.179688 | `35f8153e56bc8f68f6f9764434cfcf2622755206090f4283a34ab69a0ead9e0e` |
| EmailFolders | after | 35.686693 | 71.784353 | 11.010208 | 42.408854 | 24.864583 | `20a9994e91551d636248dd03dd7b78d52244b84daaa46ccfab5554108d065943` |
| EmailCompose | before | 35.054878 | 70.223636 | 11.201137 | 34.945312 | 6.264323 | `aa240d8ca84f024bcf9dd2fe7150f1fc7fc506c5aa6da074aaac95a50558e34a` |
| EmailCompose | after | 23.923850 | 56.057867 | 13.158072 | 53.268229 | 16.669271 | `cf7477e4c95b7efbf0f2a64e87569561629995f7a44ec026bc0c244b689367a7` |
| SMS | before | 108.959362 | 126.492500 | 6.089508 | 8.458333 | 2.367188 | `9e7733632c5e85136c6289f0314abb96e035ab5c1355031619fe438b7d2fd35f` |
| SMS | after | 10.252040 | 30.385666 | 18.477429 | 79.739583 | 33.627604 | `8482ed23e5152e1f71fb72ca73fc49bd5142ba7ba2f2b3d3c2f979c0294c43c7` |

## Comparison images

Each 960×240 PNG contains three unscaled panels in order from left to right. They show the decoded Nokia reference, the updated Gearbox frame and the per-channel absolute byte difference multiplied by four and saturated at 255. References reside in `design/references/e72/`.

| Screen | Reference | Comparison PNG |
|---|---|---|
| CalendarAgenda | `cal_agenda.jpg` | `/tmp/e72_diff_pim/CalendarAgenda_compare.png` |
| CalendarDay | `cal_day.jpg` | `/tmp/e72_diff_pim/CalendarDay_compare.png` |
| CalendarWeek | `cal_week.jpg` | `/tmp/e72_diff_pim/CalendarWeek_compare.png` |
| CalendarEvent | `cal_event.jpg` | `/tmp/e72_diff_pim/CalendarEvent_compare.png` |
| Contacts | `contacts_01.jpg` | `/tmp/e72_diff_pim/Contacts_compare.png` |
| ContactsFiltered | `contacts_02.jpg` | `/tmp/e72_diff_pim/ContactsFiltered_compare.png` |
| EmailInbox | `email_inbox_01.jpg` | `/tmp/e72_diff_pim/EmailInbox_compare.png` |
| EmailFolders | `email_inbox_02.jpg` | `/tmp/e72_diff_pim/EmailFolders_compare.png` |
| EmailCompose | `email_compose.jpg` | `/tmp/e72_diff_pim/EmailCompose_compare.png` |
| SMS | `sms_01.jpg` | `/tmp/e72_diff_pim/SMS_compare.png` |

## Verification

```text
1/3 Test #12: TestUiKitRuntime .................   Passed    0.19 sec
2/3 Test #33: TestAstra1to1Scrolling ...........   Passed    2.14 sec
3/3 Test #30: TestDesktopShell .................   Passed    2.84 sec
100% tests passed, 0 tests failed out of 3
Total Test time (real) =   2.84 sec
INVARIANTS OK (1156 C/C++ files scanned, strict=True)
LINT_EMBEDDED OK (0 issues across 1156 files, strict=False)
```

The additional capture checks passed for calendar geometry and storage, a separate 10:15 dated event and day change, contact selection and avatar placement, folder overlay, recipient completion, autocomplete color and SMS rules. No hardware run or repo-wide cppcheck was performed.

## Reproduction

Use a host Python installation with Pillow. Capture before changes against the baseline host libraries using the same two test tools from this revision. Capture after changes against the rebuilt host libraries. The capture script reuses the Ninja compiler and linker commands for TestDesktopShell.

```sh
export CMAKE_BUILD_PARALLEL_LEVEL=4
cmake --preset host-debug
ninja -C build-host -j4 TestDesktopShell
# Run once against the baseline build before applying the source changes
python3 Tests/E72PimMailDiff.py --capture before
# Run on the updated revision
ninja -C build-host -j4 TestDesktopShell TestUiKitRuntime TestAstra1to1Scrolling
ctest --test-dir build-host -j4 --output-on-failure -R '^(TestDesktopShell|TestUiKitRuntime|TestAstra1to1Scrolling)$'
python3 Tests/E72PimMailDiff.py --capture after
PYTHONPATH=/tmp/e72_diff_pim/tools python3 Tests/E72PimMailDiff.py
python3 scripts/check_invariants.py --strict
python3 scripts/lint_embedded.py
```

The comparison script writes `/tmp/e72_diff_pim/metrics.md`. Pillow was installed in the temporary output directory for this host session. All modified C++ files were formatted with clang-format and passed its dry-run check.
