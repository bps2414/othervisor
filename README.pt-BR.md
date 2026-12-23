<p align="center"><img src="brand/logo.svg" width="380" alt="Othervisor"></p>

<p align="center"><b>Jogue jogos de PS VR2 com o headset que você já tem.</b></p>

<p align="center"><a href="README.md">English</a> · Português (Brasil)</p>

O Othervisor roda num PS5 que já roda homebrew. O jogo de VR acredita que há um PS VR2 conectado; as imagens
dos dois olhos são comprimidas pelo codificador de vídeo do próprio PS5 e enviadas pela sua rede ao headset, e
a cabeça, as mãos e os botões voltam para o jogo. Sem PS VR2 e sem PC no meio.

> [!IMPORTANT]
> **Experimental.** Foi testado com um console (firmware 13.60), um headset (Quest 2) e três jogos, e os
> três abrem e desenham em VR: [Resident Evil Village, Horizon Call of the Mountain e Beat Saber](docs/GAMES.pt-BR.md).
> Uma pessoa jogou o tutorial de VR inteiro do Village e o começo do Horizon; sessões mais longas não foram testadas:
> veja [o que não foi conferido](docs/ROADMAP.pt-BR.md). Outros
> firmwares, headsets e jogos são desconhecidos, e [relatos](docs/GAMES.pt-BR.md#relatar-um-jogo) ajudam. As releases
> anteriores à 1.0 são marcadas como pré-release.

## Precisa-se de ajuda: conte o que aconteceu com o seu

Tem um Quest 3, 3S ou Pro, um firmware que não seja o 13.60 ou outro jogo de PS VR2? Teste e
[conte o que aconteceu](https://github.com/bps2414/othervisor/issues/new?template=report.md), **também se só funcionou**.
O que já foi testado, o que falta e como levar para outro headset: [headsets e firmwares](docs/HEADSETS.pt-BR.md).

## Por quê

Um PS VR2 é caro ou difícil de achar em muitos lugares, e muita gente já tem outro headset. Os jogos estão no
console que você tem; isto liga os dois.

## Como funciona

```
PS5                                                     Quest
┌───────────────────────────────┐        Wi-Fi         ┌──────────────────────┐
│ jogo ── bibliotecas falsas    │ ── imagem, som ────▶ │ app Othervisor       │
│         libOthervisorStream   │ ◀─ cabeça, mãos ──── │ (OpenXR)             │
│ serviço Othervisor + página   │ ── tela do PS5 ────▶ │ telão fora do VR     │
└───────────────────────────────┘                      └──────────────────────┘
```

Três bibliotecas de sistema falsas respondem ao jogo no lugar do PS VR2, uma quarta faz a transmissão, e um
pequeno serviço fornece a página de ajustes. Detalhes (em inglês) em [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## O que faz

- Os dois olhos do jogo no headset, H.264 ou H.265, até 2560×1440 a 60 quadros por segundo (mais que isso é
  possível e usa memória extra do jogo).
- Cabeça e mãos rastreadas; os controles do headset agem como controles Sense do PS VR2, com vibração.
- Som do jogo na TV, no headset ou nos dois.
- Fora do VR, a tela do PS5 num telão virtual, com os controles do headset como um DualSense.
- Ajustes e teste de conexão numa página servida pelo console e num painel dentro do headset.
- Atualiza o console e o headset pela rede, quando você pede.
- English, Português (Brasil) e Español.

## O que você precisa

- Um PS5 que já roda homebrew, com [ShadowMount+](https://github.com/drakmor/ShadowMountPlus) (bibliotecas
  falsas globais), Payload Manager (pldmgr), um servidor FTP e um carregador de ELF. Como preparar isso **não**
  é explicado aqui.
- Um Meta Quest 2 com modo desenvolvedor (outros Quest talvez funcionem; não testados).
- Os dois na mesma rede. O ideal é o PS5 no cabo e o Quest no Wi-Fi de 5 GHz.
- Um computador para instalar: Windows, Linux ou macOS. Para compilar as partes do PS5 você mesmo, é preciso
  Linux, ou Windows com WSL.

## Compilar

As partes do PS5, no Ubuntu 24.04 (pode ser no WSL):

```sh
sudo apt-get install -y clang-18 llvm-18 lld-18 curl unzip python3
curl -fLO https://github.com/ps5-payload-dev/sdk/releases/download/v0.43/ps5-payload-sdk.zip
echo "a9cc9929f21b2b2c5d5b309f3bab4997067c45281c0622cf4838b1aecba66fcb  ps5-payload-sdk.zip" | sha256sum -c
unzip -q ps5-payload-sdk.zip && mv ps5-payload-sdk ~/ps5-payload-sdk-0.43

python3 ps5/libraries/build.py
python3 ps5/service/build.py
```

O app do headset, no Windows, Linux ou macOS, precisa do [uv](https://docs.astral.sh/uv/), de um JDK 17
(`JAVA_HOME`) e do Android SDK (`ANDROID_HOME`) com NDK 28, build-tools e uma plataforma:

```sh
uv run --no-project python quest/build.py
```

Tudo vai para `dist/`. Mais em [docs/BUILDING.md](docs/BUILDING.md).

## Instalar

Os arquivos prontos estão em [Releases](https://github.com/bps2414/othervisor-releases/releases): o zip traz o instalador
e tudo o que ele instala, sem precisar compilar.

**No Windows:** descompacte e dê dois cliques em `Install-Windows.bat`. Abre um instalador no navegador: ele
acha o PS5, mostra quando o Quest está pronto, instala com um botão e também remove. Em outros sistemas:
`uv run --no-project python installer/ui.py`.

Na mão, em qualquer sistema: com o console ligado e o homebrew rodando, o Quest no USB com o modo desenvolvedor permitido e o `adb`
disponível (Android platform-tools):

```sh
uv run --no-project python othervisor.py install --host ENDERECO_DO_PS5
```

Ele copia as bibliotecas e o serviço, põe o serviço no carregamento automático, cria um atalho na aba Mídia da tela inicial e
instala o app. Depois abra o **Othervisor** no headset e inicie um jogo de PS VR2 do zero. `uninstall` devolve
o console como era. Passo a passo em [docs/INSTALL.pt-BR.md](docs/INSTALL.pt-BR.md).

## Conferir um arquivo baixado

Para arquivos de uma release, compare com o `SHA256SUMS.txt` dela
(`sha256sum -c SHA256SUMS.txt`, ou `Get-FileHash` no PowerShell) e confira quem assinou o app:

```sh
apksigner verify --print-certs Othervisor.apk
```

As releases deste projeto são assinadas com o certificado
`SHA-256 e9f5639c7157cd8d6052525531fe7a736f4843431474c5addad3c53afc55775e`. Um app compilado por você é
assinado com a sua própria chave.

## Guias

[Instalação](docs/INSTALL.pt-BR.md) · [Uso e controles](docs/USAGE.pt-BR.md) ·
[Ajustes](docs/SETTINGS.pt-BR.md) · [Jogos](docs/GAMES.pt-BR.md) ·
[Headsets e firmwares](docs/HEADSETS.pt-BR.md) ·
[Problemas](docs/TROUBLESHOOTING.pt-BR.md) · [Mudanças](CHANGELOG.pt-BR.md) · [História](docs/HISTORY.pt-BR.md) ·
[Próximos passos e limites](docs/ROADMAP.pt-BR.md) · [Contribuir](CONTRIBUTING.pt-BR.md) ·
[Segurança](SECURITY.pt-BR.md)

Para quem desenvolve (em inglês): [arquitetura](docs/ARCHITECTURE.md), [protocolo](docs/PROTOCOL.md),
[compilação](docs/BUILDING.md), [testes](docs/TESTS.md) e as ferramentas em [docs/tools](docs/tools/SIMULATORS.md).

## Perguntas

**Funciona com o meu jogo?** Três jogos rodaram em VR, um deles mal foi testado: veja [docs/GAMES.pt-BR.md](docs/GAMES.pt-BR.md). Os
outros são desconhecidos.

**Pode estragar o jogo?** Os arquivos do jogo não são alterados. As bibliotecas são trocadas só na memória,
pelo ShadowMount+, e o `uninstall` as remove.

**É seguro para o console?** É homebrew num console modificado: não há como prometer. Veja
[SECURITY.pt-BR.md](SECURITY.pt-BR.md).

**Precisa de internet?** Para jogar, não: tudo fica na sua rede. O PS5 pergunta ao GitHub de vez em quando se há
versão nova, e só baixa quando você manda.

**Headset de PC VR?** Não há suporte. O protocolo não depende do Quest, mas só existe o app do Quest.

## Créditos

Construído sobre o trabalho de outros: [ampr_emu](https://github.com/drakmor/ampr_emu),
[Ghost VR](https://github.com/theghostonline1/Ghost-VR), [OmniPad-PS5](https://github.com/diegobarbosaa/OmniPad-PS5),
[ps5-encoder](https://github.com/jpsantosbembe/ps5-encoder), [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk)
e outros, com o que veio de cada um em [NOTICE.md](NOTICE.md).

## Licença e aviso

[GPL-3.0-or-later](LICENSE). Sem garantia.

O Othervisor é um projeto independente. Não é afiliado, endossado nem apoiado pela Sony Interactive
Entertainment ou pela Meta. "PlayStation", "PS5", "PS VR2", "Quest" e os nomes dos jogos pertencem aos donos.
O projeto não distribui nenhum arquivo da Sony, da Meta ou de jogos. Use só com o seu próprio console e jogos
comprados. Ele não explica como modificar um console nem ajuda a obter jogos ou firmware; modificar um console
pode anular a garantia e violar os termos dos serviços dele, e é responsabilidade sua.
