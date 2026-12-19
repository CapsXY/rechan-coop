# Co-op local no ReChan

Este fork adiciona um modo co-op local para dois jogadores: um segundo Jackie
Chan (P2) joga junto com o Jackie original (P1). Base: ReChan commit `66eefb1`.

## Controles

Em **Opções > Controle** ficam três itens novos:

| Opção | Valores | Padrão |
|---|---|---|
| Co-op | ligado / desligado | ligado |
| Jogador 1 | Teclado, Gamepad 1, Gamepad 2 | Teclado |
| Jogador 2 | Teclado, Gamepad 1, Gamepad 2 | Gamepad 1 |

- Escolher para um jogador o dispositivo do outro troca os dois.
- Os menus aceitam qualquer dispositivo.
- As opções ficam salvas na seção `[coop]` do arquivo de configurações.
- A variável de ambiente `RECHAN_COOP=0` força o co-op desligado.

## Comportamento

- **Entrada do P2:** durante a gameplay, o HUD mostra "JACKIE 2 - PRESS START TO JOIN". O P2 entra quando aperta Start no dispositivo dele (Esc, se for o teclado). Ele nasce em cima do P1. Até entrar, o Start do P2 não pausa o jogo.
- **Camisa:** o P2 usa camisa preta. O logo continua colorido. Isso não vale no modo de textura real (debug).
- **HUD:** a barra de vida do P2 aparece abaixo da do P1.
- **Morte do P2:** por vida zerada ou área mortal. Não custa vida nem reinicia a fase. O P2 sai de cena, com "K.O." no HUD, e só volta quando o P1 perde uma vida ou a fase muda. Ao voltar, aparece junto do P1 com a vida cheia.
- **Cutscenes:** todo comando do diretor de cena para o P1 (posição, ângulo, animação, entrar e sair do modo cutscene) é repetido no P2, 150 unidades ao lado. Se o P2 se afastar durante a cutscene, ele é trazido de volta. No fim da cutscene, ele volta para o controle do jogador.
- **Distância máxima:** se o P2 ficar a mais de 7000 unidades (horizontal) ou 3000 (vertical) do P1, ele volta para junto do P1.
- **Câmera:** segue o ponto médio entre os dois e recua à medida que eles se separam. Começa a recuar com 1200 unidades de separação, 0,6 por unidade, até 3500 a mais. Nas cutscenes, segue só o P1.
- **Inimigos e chefes:** atacam o Jackie mais próximo. Só trocam de alvo quando o outro está 1,5x mais perto.
- **Ativação de áreas:** os dois jogadores ativam zonas e sub-zonas.
- **Esmagadores, explosões e armadilhas:** atingem os dois.
- **Fogo amigo:** os golpes de um Jackie não acertam o outro.

Ainda só consideram o P1:
- as vidas;
- o carregamento de blocos da fase (por isso existe a distância máxima);
- a vibração do controle.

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
| `src/ai/activezn.cpp`, `crusher.cpp` | Zonas ativadas por qualquer jogador; o esmagador pega o P2. |
| `src/extra/customhudmgr.*` | Cartão do P2: vida, "Press Start" e K.O. |
| `src/extra/fecustommenumgr.*`, `src/pc/settings.cpp`, `res/pc/text/*` | Opções de co-op e dispositivos. |
| `src/gen/charmgr.cpp`, `src/ai/humanoid.cpp` | Registra as paletas da camisa (`Logo1`, `w1New`, `w2New`) e troca por versões escuras enquanto o P2 é desenhado. |
| `vendor/libp3d` (`input.*`, `pddidev.h`, `glrender.*`, `glgamepadrumble_sdl.*`) | Leitura de um segundo gamepad. |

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
- **Fora de cena:** o P2 nocauteado é retirado de `AI::humanoidList` e do
  `FightingCollision`, então não pensa, não é desenhado e não colide. Antes do
  unload da fase, ele volta para a lista, para ser apagado normalmente.

## Build (Windows)

Requer Visual Studio 2026 com "Desktop development with C++" (`toolset "v145"`).
Veja [BUILDING.md](BUILDING.md).

```powershell
premake5 vs2026
```

Abra `build/rechan.slnx`, selecione Release x64 e compile. Coloque a sua imagem do
disco NTSC-U (`.bin` ou `.iso`) em `bin/discimage/`.
