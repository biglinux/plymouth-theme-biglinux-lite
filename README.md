# BigLinux Lite — tema Plymouth desenhado em C

Plugin nativo do Plymouth: não usa sequência de PNG nem o interpretador de
scripts. O logo é vetorial (curvas embutidas no código) e todo o resto é
calculado na hora. Só a área que muda é redesenhada, a 30 quadros por segundo.

## O que aparece

- Entrada: partículas vindas dos dois lados formam o logo (só no boot).
- Espera: dois arcos orbitando e um brilho que cruza o logo.
- Barra de progresso real do boot; porcentagem nas atualizações.
- Senha de disco (LUKS) e perguntas, com indicador de Caps Lock.
- Últimas mensagens de boot (`display-message`).

## Compilar, testar e instalar

```sh
make                      # precisa de plymouth, gcc, make e pkgconf
sudo make install
sudo ./tools/testar.sh    # janela de teste, sem reiniciar
sudo systemctl enable biglinux-lite-show-log.service   # mensagens do boot
sudo plymouth-set-default-theme -R biglinux-lite
```

Para voltar ao tema anterior: `sudo plymouth-set-default-theme -R biglinux`.

O plugin é compilado contra a API do Plymouth instalado. Após uma atualização
do Plymouth, recompile o pacote.

## Ajustes

Em `biglinux-lite.plymouth`: `Font` e `MessageLines` (0 esconde as mensagens).
Tamanhos, cores e tempos ficam no início de `src/render.c`.

## Desenvolvimento

| Comando        | Efeito                                              |
|----------------|-----------------------------------------------------|
| `make preview` | gera `build/preview.mp4` sem o Plymouth (ffmpeg)    |
| `make bench`   | mede o tempo de desenho por quadro                  |
| `make logo`    | recria `src/logo_data.h` a partir de `assets/*.svg` |

`src/render.c` não depende do Plymouth; `src/plugin.c` faz a ligação.

## Empacotamento

`pkgbuild/PKGBUILD` gera `plymouth-theme-biglinux-lite` (x86_64 e aarch64) a
partir deste repositório. Instalar o pacote torna este o tema do boot e liga o
`biglinux-lite-show-log.service`, que mostra as mensagens do systemd.

Para a passagem até o Plasma Login Manager sem a tty aparecer, é preciso também
o `plasma-login-manager-theme-biglinux` com o suporte a splash.

## Verificações

`make` deve compilar sem avisos. `systemd-exposure.json` fixa a nota de
exposição do `biglinux-lite-show-log.service`:

```sh
systemd-analyze security --offline=yes system/biglinux-lite-show-log.service
```

O serviço roda como root porque o `plymouthd` só atende root.
