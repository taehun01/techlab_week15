# 메인화면 (Main Menu)

참고 화면: [img/main-menu-reference.webp](img/main-menu-reference.webp) — 원작 뷰파인더의 메인 메뉴. 레이아웃만 참고한다.

## Why (목표)

게임잼 빌드(KurisuGame)를 켰을 때 바로 스테이지로 떨어지지 않고, 참고 화면처럼 생긴 메인화면에서 시작하게 한다.

- 어두운 배경, 왼쪽에 둥근 모서리의 큰 "뷰파인더" 창, 창 안에 게임 장면 + 네 모서리 흰색 프레임 브래킷
- 창 아래에 게임 제목 **Junglefinder**
- 오른쪽에 둥근 아이콘 + 한글 라벨 메뉴 세로 배치, 마우스를 올린 항목은 강조색(참고 화면의 분홍)으로
- 창 안 장면은 **정적 스크린샷 이미지** (엔진의 오프스크린 PNG 캡처로 VF_01 등 스테이지를 한 장 찍어 사용)

## 메뉴 항목과 동작

| 항목 | 동작 |
|---|---|
| 게임 시작 | 첫 스테이지 `VF_01_AharonStudio`로 이동 |
| 설정 | 설정 화면/패널 열기 (내용은 최소한, 돌아가기 가능) |
| 크레딧 | 크레딧 화면/패널 열기 (돌아가기 가능) |
| 나가기 | 게임 종료 |

## Success (완료 기준)

- `DefaultGame.ini`의 시작 맵이 메인화면이고, 실행하면 메인화면이 뜬다
- 게임 시작 → VF_01 로드, 나가기 → 종료, 설정/크레딧 → 열고 닫힘
- 마우스 호버 강조가 보인다
- 실제 실행 화면 캡처로 확인

## Constraint / 참고한 엔진 구조

- 자체 엔진(Kurisu)의 UI 시스템 사용: `Source/Runtime/UI` (UUserWidget, UButton, UTextBlock, UImage, FUIDrawList). `UViewfinderWidget`처럼 Paint에서 직접 그리는 방식도 가능
- 맵 전환은 `UGameplayStatics::OpenLevel`, 종료는 `PostQuitMessage(0)` 선례 있음
- Pretendard 폰트 아틀라스에 필요한 한글 글리프가 있음

## Out of scope (하지 않을 것)

- 원작 VIEWFINDER 로고, Thunderful/Sad Owl Studios 로고, 저작권·버전 문구, 방송 오버레이 등 참고 이미지의 브랜딩 요소
- 슬롯(세이브/로드) 기능
- 실시간 3D 프리뷰 (정적 이미지로 충분)
- 설정 항목의 실제 기능 확장(필요 최소한만), 메뉴 사운드·전환 애니메이션 등 요청하지 않은 연출
