-- Generated from Riot Data Dragon 16.23.1. Run Setup/Tools/SyncGarenRiotItems.ps1 to refresh.
return {
    { Id="Sword", RiotId="1036", Version="16.23.1", Name="롱소드", Short="검", Category="Attack", Search="sword long attack", Description="공격력이 약간 증가합니다.", Cost=350, Sell=245, Attack=10 },
    { Id="Crystal", RiotId="1028", Version="16.23.1", Name="루비 수정", Short="수정", Category="Defense", Search="ruby crystal health", Description="체력이 증가합니다.", Cost=400, Sell=280, Health=150 },
    { Id="Boots", RiotId="1001", Version="16.23.1", Name="장화", Short="장화", Category="Utility", Search="boots speed move", Description="이동 속도가 약간 증가합니다.", Cost=300, Sell=210, Move=25, Unique=true },
    { Id="Shield", RiotId="1054", Version="16.23.1", Name="도란의 방패", Short="방패", Category="Defense", Search="doran shield defense", Description="인내의 집중력\n5초마다 체력을 4 회복합니다. \n챔피언에게 피해를 입으면 8초 동안 체력을 회복합니다.\n\n도움의 손길\n미니언에게 기본 공격 시 5의 추가 물리 피해를 입힙니다.", Cost=450, Sell=180, Health=110, Regen=0.8, MinionDamage=5, HitRegenMax=45, HitRegenDuration=8 },
    { Id="Potion", RiotId="2003", Version="16.23.1", Name="체력 물약", Short="물약", Category="Consumable", Search="potion heal health consumable", Description="사용\n15초에 걸쳐 120의 체력을 회복합니다.", Cost=50, Sell=20, Heal=120, Duration=15 },
}
