# Co-op local no ReChan

Este fork adiciona um modo co-op local para dois jogadores: um segundo Jackie
Chan (P2) joga junto com o Jackie original (P1). Base: ReChan commit `66eefb1`.

## Controles

| Jogador | Dispositivo |
|---|---|
| P1 | teclado e mouse (pad 0) |
| P2 | gamepad (pad 1, analógico) |

Com o co-op ligado, o gamepad não controla mais o P1 nem os menus do PC: use o
teclado nos menus. Para jogar sozinho como no ReChan original, defina a variável
de ambiente `RECHAN_COOP=0` antes de abrir o jogo.

## Comportamento

- **Entrada do P2:** o P2 nasce em cima do P1 no primeiro quadro de gameplay de
  cada fase. A colisão entre os dois os afasta.
- **Cutscenes:** todo comando do diretor de cena para o P1 (posição, ângulo,
  animação, entrar e sair do modo cutscene) é repetido no P2, 150 unidades ao
  lado. Se o P2 se afastar durante a cutscene, ele é trazido de volta. No fim
  da cutscene, ele volta para o gamepad.
- **Morte do P2:** não custa vida nem reinicia a fase. O P2 reaparece em cima do
  P1, com a vida cheia. Isso vale para vida zerada e para áreas mortais.
- **Distância máxima:** se o P2 ficar a mais de 7000 unidades (horizontal) ou
  3000 (vertical) do P1, ele volta para junto do P1.
- **Câmera:** segue o ponto médio entre os dois e recua à medida que eles se
  separam. Começa a recuar com 1200 unidades de separação, 0,6 por unidade, até
  3500 a mais. Nas cutscenes, segue só o P1.
- **Inimigos e chefes:** atacam o Jackie mais próximo. Só trocam de alvo quando
  o outro está 1,5x mais perto.
- **Fogo amigo:** os golpes de um Jackie não acertam o outro.

Ainda só consideram o P1:
- HUD;
- vidas e checkpoints;
- ativação de zonas;
- projéteis e explosões (não verificado).

## Implementação

O núcleo fica em `src/extra/coop.h` e `src/extra/coop.cpp`. O resto são ganchos
pequenos no código do ReChan:

| Arquivo | Mudança |
|---|---|
| `src/pc/inputaction.*` | Modo "split". Teclado e mouse vão só para o P1. O gamepad ganha estados próprios (`GetPad2Buttons`, `GetPad2Analog`). |
| `src/gen/control.cpp` | `ServiceHostPads`/`CommitHostPads` alimentam o pad 1 com o gamepad. |
| `src/gen/main.cpp` | Liga o modo split conforme `Coop::IsEnabled()`. |
| `src/ai/player.cpp` | O construtor do P2 não toma o `s_player`. `_Dead` e `Think` fazem o P2 reaparecer. |
| `src/gen/ai.cpp` | `Populate` agenda o P2. `MoveThings` chama `Coop::Update()`. `UnPopulate` avisa o unload. |
| `src/gen/world.cpp` | Área mortal (`SwitchPlayerDeathVol`) faz o P2 reaparecer em vez de rodar o script de morte. |
| `src/gen/director.cpp` | `ProcessHumanoidFunc` repete no P2 os comandos dados ao P1. |
| `src/gen/camera.cpp` | `FollowPath` e `RigidCam` miram o ponto médio e recuam a câmera. |
| `src/ai/behaviour.cpp` | IA dos inimigos: `Player::s_player` vira `Coop::TargetFor(owner)` (22 pontos). |
| `src/ai/humanoid.cpp` | 19 checagens `this == s_player` viram `Coop::IsPlayer(this)`. |
| `src/ai/colfight.cpp` | `CheckAttack` ignora golpes entre os dois jogadores. |

### Por que o P2 precisa de tratamento especial

- **Variável global:** `Player::s_player` (no PS1, `thePlayer`) é usado em mais de
  300 pontos. O P1 continua sendo essa variável. O P2 é um `Player` extra, guardado
  em `Coop::GetP2()`.
- **Modelo 3D:** o modelo vem do ponto de nascimento no banco de dados da fase,
  pelo atributo 5 (`modelHash`), que o P1 já não guarda depois de criado. O P2 usa
  o `nameCRC` do modelo do P1. Sem modelo, o P2 fica invisível e a colisão com o
  chão o ignora, então ele cai pela fase.
- **Morte:** `Player::_Dead` e as áreas mortais rodam o script de morte da fase,
  que tira uma vida e recarrega a fase.

## Build (Windows)

Requer Visual Studio 2026 com "Desktop development with C++" (`toolset "v145"`).
Veja [BUILDING.md](BUILDING.md).

```powershell
premake5 vs2026
```

Abra `build/rechan.slnx`, selecione Release x64 e compile. Coloque a sua imagem do
disco NTSC-U (`.bin` ou `.iso`) em `bin/discimage/`.
