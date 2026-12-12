# Wallpaper HUD 앱 업데이트 계약

정식 피드는 GitHub 저장소 `d-meloper/dmelopers-wallpaper-hud`(숫자 ID `1488742530`)의 `main` 브랜치에 `updates/app-v1.json`으로 게시한다. 시험 채널은 별도의 저장소·숫자 ID·설치 식별자·프로필을 쓴다. 앱 업데이트는 고정된 GitHub 저장소와 HTTPS를 신뢰한다. 콘텐츠 카탈로그는 기존 Minisign 정책으로 검증한다.

## 피드와 설치기 검증

- [피드 스키마](v1/feed.schema.json)의 버전, 순번, 상태, 태그 및 설치 파일 필드를 유지한다. 앱은 `api.github.com/repositories/<ID>/contents/updates/app-v1.json?ref=main`에서 GitHub API의 원문 형식으로 피드를 읽는다. 활성 피드는 같은 숫자 ID 아래 정확한 태그의 공개 변경 불가 Release를 가리켜야 한다.
- GitHub API가 반환한 태그, 첨부 파일명·크기·SHA-256을 피드와 대조한다. 다운로드는 기존의 태그별 GitHub URL과 검증된 CDN 리디렉션을 사용한다. 내려받은 파일과 설치기 인계 직전의 파일 크기·SHA-256을 확인한다. 확인, 다운로드 시작 전과 인계 직전에 공식 피드와 Release를 다시 읽는다.
- 순번·버전 역행, 같은 순번의 다른 피드, 같은 버전의 다른 파일, 채널 또는 설치 ID 불일치를 거부한다. 높은 순번의 `withdrawn` 피드는 그 버전 설치를 막는다. 이전 서명 방식의 로컬 테스트 기록은 마이그레이션 대상으로 사용하지 않으며 정식 피드의 첫 순번은 `1`이다.

## 발행

1. 승인된 배포 작업에서 GitHub 저장소의 변경 불가 Release 설정을 활성화한다. 정확한 태그의 안정판 Release에 검증된 최종 `setup.exe`를 첨부한다. 피드를 바꾸기 전에 공개 Release의 자산이 익명으로 내려받히는지 확인한다.
2. `app_release.py --policy <파일> draft`로 `installer-receipt.json`과 순번에 결속한 JSON을 만든다. 공개 정책 파일에는 `channel`, `repository`, `repositoryId`, `bundleUpgradeCode`, `msiUpgradeCode`를 넣는다. 코어와 WiX 영수증의 앱 출처는 `github-immutable-release`로 기록한다.
3. `seal --payload <피드> --receipt <영수증> --verification <독립 추출 보고서> --output <새 디렉터리>`로 정확한 로컬 후보와 공개 Release를 확인한다. 첫 발행은 `--first-publication`으로 공개 `main`에 피드가 없음을 확인한다. 이후에는 `--previous <이전 발행 루트>`로 현재 공개 피드와 이전 검증 기록을 대조한다. 승인된 배포 작업에서 `updates/app-v1.json`을 게시하고 `verify-public --expected <봉인 루트>`로 실제 피드와 파일을 다시 읽는다.
4. 철회할 때는 기존 버전과 자산 식별자를 사용하여 더 높은 순번의 `withdrawn` 피드를 발행한다. `--offline-fixture --readback <로컬 파일>`은 별도 시험 채널의 로컬 검증에 사용한다.

## 설치된 USER 연결

- 정식 USER는 `cmake/app-update.cmake`를 포함하고 `hud_configure_app_update(WallpaperHUD)`를 `wallpaper_hud_release_transport` 정의 뒤 호출한다. 이 진입점은 설치 식별자를 WiX와 공유하고, 생성한 `hud_app_update_policy.hpp`에서 `hud::app_update::compiledPolicy()`를 제공한다. 빌드 입력은 `HUD_APP_UPDATE_CHANNEL`(`stable` 또는 `test`), `HUD_APP_UPDATE_REPOSITORY`(시험 전용), `HUD_APP_UPDATE_REPOSITORY_ID`다. 정식 배포 빌드에는 확인된 `1488742530`을 지정한다. 저장소 ID를 비워 둔 로컬 빌드는 업데이트 조회를 비활성화한다.
- `src/native/domains/app_update/app_update.hpp`의 `Service`는 컴파일된 정책, 설치 버전, 해당 채널의 `localRoot`, `cacheRoot`를 받는다. 수락한 피드 원문은 `localRoot`의 `app-update/accepted-feed-github.json`에 원자적으로 보관하고 단계별 다운로드는 `cacheRoot`에 둔다. `check()`가 반환한 `Candidate`를 native가 유지한다. 설정 `appUpdate` 모델은 버전·크기·현재 작업의 요청 ID와 결과를 표시한다. `app.update.check`와 `app.update.confirm`은 별도 사용자 동작이다. `confirm`은 새 작업 `requestId`와 화면에 표시된 후보 `version`을 보내며, 네이티브는 보관한 후보와 그 버전을 대조하고 공식 피드 원문과 변경 불가 Release를 다시 확인한다. `app.update.cancel`의 `targetRequestId`는 현재 취소 가능한 작업을 가리킨다. 원격 URL·경로·서명·설치 인수는 WebView 입력으로 받지 않는다.
- 승인된 후보는 worker에서 `stage()` → `prepareHandoff()` → `Handoff::waitReady()`를 마친다. 공용 HTTPS 전송에서 다운로드 전체 시간은 최대 10분이다. 기존 USER 저장·정상 종료 장벽의 마지막 성공 콜백에서만 `Handoff::permitAfterDurableSave()`를 한 번 호출한다. `false`는 종료 실패로 처리한다. 준비 실패·저장 실패·취소에서는 `Handoff::cancel()`을 호출한다.
- 정식 USER 시작은 `installer/wix/maintenance_gate.hpp`의 `hud::setup::acquireMaintenanceGate(localRoot)`로 얻은 핸들을 실행 동안 유지한다. `localRoot`는 `hud::installedUserProfilePaths()`에서 얻는다. Burn은 검증된 부모 프로세스가 정상 종료한 뒤 같은 설치 잠금을 얻고 파일 변경을 시작한다. 적용 성공과 설치 파일 확인 뒤 잠금을 해제하고 같은 사용자로 새 앱을 연다. 이 잠금과 별도로 기존 장면·라이브러리의 프로필 저장 잠금을 유지한다.

## 로컬 회귀 검증

`python -B -X utf8 tests/app_release_tools_tests.py`로 봉인과 공개 읽기 정책을 로컬 응답으로 확인한다. `tests/release_transport`의 독립 CMake 프로젝트에 피드 파서와 네트워크 요청 전 전송 정책을 각각 검증하는 `HudAppUpdateFeedTests`, `HudAppUpdateTransportTests`가 있다. 실제 설치·업데이트·제거의 확인은 정확한 설치 후보와 격리 프로필에서 별도로 기록한다.
