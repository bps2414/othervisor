<p align="center"><img src="brand/readme/banner.svg" width="100%" alt="Othervisor: o sol se põe no vão de um visor e vira a logo"></p>

<h1 align="center">Jogue jogos de PS VR2 (PSVR2) com o headset que você já tem.</h1>

<p align="center">
<a href="https://bps2414.github.io/othervisor/pt-BR/"><b>Site</b></a> ·
<a href="https://github.com/bps2414/othervisor-releases/releases"><b>Baixar</b></a> ·
<a href="#começar"><b>Instalar</b></a> ·
<a href="docs/GAMES.pt-BR.md"><b>Jogos</b></a> ·
<a href="docs/TROUBLESHOOTING.pt-BR.md"><b>Ajuda</b></a> ·
<a href="README.md"><b>English</b></a>
</p>

<p align="center">
<a href="https://github.com/bps2414/othervisor-releases/releases"><img src="https://img.shields.io/github/v/release/bps2414/othervisor-releases?include_prereleases&label=vers%C3%A3o&labelColor=0b1a20&color=ff8f5e" alt="Última versão"></a>
<a href="https://github.com/bps2414/othervisor/actions/workflows/ci.yml"><img src="https://github.com/bps2414/othervisor/actions/workflows/ci.yml/badge.svg" alt="CI"></a>
<a href="LICENSE"><img src="https://img.shields.io/badge/licen%C3%A7a-GPL--3.0--or--later-46656f?labelColor=0b1a20" alt="GPL-3.0-or-later"></a>
<img src="https://img.shields.io/badge/estado-experimental-ffcf7a?labelColor=0b1a20" alt="Experimental">
</p>

O Othervisor roda num PS5 que já roda homebrew e transmite jogos de PlayStation VR2 (PS VR2 / PSVR2) sem fio para outro
headset de VR (Meta Quest 2 primeiro). O jogo acredita que há um PS VR2 conectado; os dois olhos vão pela sua rede local
em VR 6DoF, e a sua cabeça, mãos e botões voltam para o jogo. Sem PS VR2 e sem PC no meio.

Um PS VR2 é caro ou difícil de achar em muitos lugares, e muita gente já tem outro headset. Os jogos estão no console que
você tem; isto liga os dois.

> [!IMPORTANT]
> **Experimental.** Foi testado com um console, um headset e três jogos, e sessões longas não foram testadas: veja
> [o que não foi conferido](docs/ROADMAP.pt-BR.md). As releases anteriores à 1.0 são marcadas como pré-release.

<table>
<tr>
<td width="50%"><img src="brand/readme/waiting.webp" alt="Dentro do headset: um céu de fim de tarde e um cartão avisando que está procurando o PS5"></td>
<td width="50%"><img src="brand/readme/settings.webp" alt="A página de ajustes do console: tudo pronto, Quest 2 na rede"></td>
</tr>
<tr>
<td align="center">No headset, enquanto ele acha o PS5</td>
<td align="center">A página de ajustes, servida pelo console</td>
</tr>
</table>

## O que já funciona

| Jogo | Em VR | O que uma pessoa jogou |
|---|:---:|---|
| Resident Evil Village | ✅ | o tutorial de VR inteiro: cabeça, mãos e tiros |
| Horizon Call of the Mountain | ✅ | o começo do jogo |
| Beat Saber | ✅ | começou uma música; mal foi testado |
| Outros jogos de PS VR2 | ? | desconhecido |

| | Funciona | Ninguém testou ainda |
|---|---|---|
| **Headset** | Meta Quest 2 | Quest 3, 3S, Pro e o primeiro Quest |
| **Firmware do console** | 13.60 | qualquer outro |

O que foi visto e o que ainda está errado em cada um: [jogos](docs/GAMES.pt-BR.md) e
[headsets e firmwares](docs/HEADSETS.pt-BR.md).

## Como funciona

<p align="center"><img src="brand/readme/how-it-works.pt-BR.svg" width="100%" alt="O PS5 manda imagem e som pelo Wi-Fi para o headset, e o headset devolve cabeça, mãos e botões"></p>

1. Três bibliotecas de sistema falsas respondem ao jogo no lugar do PS VR2.
2. Uma quarta, a `libOthervisorStream`, comprime as imagens dos dois olhos com o codificador de vídeo do próprio PS5 e as envia.
3. O app no headset mostra as imagens e devolve cabeça, mãos e botões.
4. Fora do VR, um pequeno serviço envia a tela do PS5 e fornece a página de ajustes.

Os detalhes estão na [arquitetura](docs/ARCHITECTURE.md) (em inglês).

## O que faz

**No jogo**

- Os dois olhos, em H.264 ou H.265, até 2560×1440 a 60 quadros por segundo. Mais que isso é possível e usa memória extra do jogo.
- Cabeça e mãos rastreadas. Os controles do headset agem como controles Sense do PS VR2, com vibração.
- Som na TV, no headset ou nos dois.

**Fora do VR**

- A tela do PS5 num telão virtual, com os controles do headset como um DualSense.

**Ajustes e atualizações**

- Uma página no console e um painel dentro do headset, com um teste de conexão que escolhe a melhor imagem.
- Atualiza o console e o headset pela rede, quando você pede.
- English, Português (Brasil) e Español.

## Latência

Números preliminares medidos em um PS5 e um Meta Quest 2 no Wi-Fi de 5 GHz (ainda sendo medido em mais cenários e
versões; descrevem aquele ambiente, não uma garantia):

| Cenário | Resultado medido |
|---|---|
| 2560×1440 a 60 fps, 30 Mbit/s (Recomendado) | **64–72 ms** do jogo até a tela (Resident Evil Village: ~71 ms a 59 fps) |
| 2560×1440 a 120 Hz, 10 bits (Beat Saber, tela inicial) | **~61 ms**, 103–119 fps |
| 3840×2160 (4K) a 60 fps, 10 bits, 60 Mbit/s | **85–88 ms** (75–79 ms em 8 bits com 32 MB extras) |
| Só o lado do PS5 (cabo até PC, 1440p60 H.265) | **0,9 ms** conversão GPU, **4,5–6 ms** codificação, **22–23 ms** até o PC |

O app do headset redesenha cada imagem para a posição atual da cabeça, o que esconde quase todo o atraso ao olhar em
volta; as mãos e os acontecimentos do jogo ainda carregam o atraso completo. As tabelas completas estão nas
[medições da arquitetura](docs/ARCHITECTURE.md#measurements) (em inglês).

## Começar

**Você precisa de**

| | O quê |
|---|---|
| **PS5** | que já roda homebrew, com [ShadowMount+](https://github.com/drakmor/ShadowMountPlus) (bibliotecas falsas globais), Payload Manager (pldmgr), um servidor FTP e um carregador de ELF. Como preparar isso **não** é explicado aqui |
| **Headset** | um Meta Quest 2 com modo desenvolvedor. Outros Quest talvez funcionem; não testados |
| **Rede** | os dois na mesma. O ideal é o PS5 no cabo e o Quest no Wi-Fi de 5 GHz |
| **Computador** | só para instalar: Windows, Linux ou macOS |

**Instale**

1. Baixe o zip em [Releases](https://github.com/bps2414/othervisor-releases/releases) e descompacte. Ele traz o instalador
   e tudo o que ele instala.
2. No Windows, dê dois cliques em `Install-Windows.bat`. Em outros sistemas, rode `uv run --no-project python installer/ui.py`.
   Abre um instalador no navegador: ele acha o PS5, mostra quando o Quest está pronto e instala com um botão.
3. Abra o **Othervisor** no headset e inicie um jogo de PS VR2 do zero.

O mesmo instalador remove tudo. Passo a passo, com o primeiro uso: [instalação](docs/INSTALL.pt-BR.md).

<details>
<summary><b>Instalar na mão, pela linha de comando</b></summary>

<br>

Com o console ligado e o homebrew rodando, o Quest no USB com o modo desenvolvedor permitido e o `adb` disponível (Android
platform-tools):

```sh
uv run --no-project python othervisor.py install --host ENDERECO_DO_PS5
```

Ele copia as bibliotecas e o serviço, põe o serviço no carregamento automático, cria um atalho na aba Mídia da tela
inicial e instala o app. `uninstall` devolve o console como era.

</details>

<details>
<summary><b>Conferir um arquivo baixado</b></summary>

<br>

Compare os arquivos de uma release com o `SHA256SUMS.txt` dela (`sha256sum -c SHA256SUMS.txt`, ou `Get-FileHash` no
PowerShell) e confira quem assinou o app:

```sh
apksigner verify --print-certs Othervisor.apk
```

As releases deste projeto são assinadas com o certificado
`SHA-256 e9f5639c7157cd8d6052525531fe7a736f4843431474c5addad3c53afc55775e`. Um app compilado por você é assinado com a
sua própria chave.

</details>

## Precisa-se de ajuda: conte o que aconteceu com o seu

Tem um Quest 3, 3S ou Pro, um firmware que não seja o 13.60 ou outro jogo de PS VR2? Teste e
**[conte o que aconteceu](https://github.com/bps2414/othervisor/issues/new?template=report.md)**, também se só funcionou.
O que falta, e como levar para outro headset: [headsets e firmwares](docs/HEADSETS.pt-BR.md).

## Guias

| Para jogar | Para desenvolver (em inglês) |
|---|---|
| [Instalação](docs/INSTALL.pt-BR.md) | [Arquitetura](docs/ARCHITECTURE.md) |
| [Uso e controles](docs/USAGE.pt-BR.md) | [Protocolo](docs/PROTOCOL.md) |
| [Ajustes](docs/SETTINGS.pt-BR.md) | [Compilação](docs/BUILDING.md) |
| [Jogos](docs/GAMES.pt-BR.md) | [Testes](docs/TESTS.md) |
| [Headsets e firmwares](docs/HEADSETS.pt-BR.md) | [A bancada](docs/tools/WORKBENCH.md) |
| [Problemas](docs/TROUBLESHOOTING.pt-BR.md) | Ferramentas: [simuladores](docs/tools/SIMULATORS.md), [console](docs/tools/CONSOLE.md), [headset](docs/tools/QUEST.md), [medições](docs/tools/MEASURE.md) |
| [Mudanças](CHANGELOG.pt-BR.md) e [história](docs/HISTORY.pt-BR.md) | [Contribuir](CONTRIBUTING.pt-BR.md) (em português) |
| [Próximos passos e limites](docs/ROADMAP.pt-BR.md) | [Segurança](SECURITY.pt-BR.md) (em português) |

## Compilar

Só para quem quer mudar algo: os arquivos prontos estão em [Releases](https://github.com/bps2414/othervisor-releases/releases).
As partes do PS5 são compiladas no Linux ou WSL com o PS5 payload SDK; o app do headset, no Windows, Linux ou macOS com o
Android SDK. A [compilação](docs/BUILDING.md) (em inglês) diz como preparar cada um.

```sh
python3 ps5/libraries/build.py
python3 ps5/service/build.py
uv run --no-project python quest/build.py
```

Tudo vai para `dist/`.

## Perguntas

<details>
<summary><b>Funciona com o meu jogo?</b></summary>
<br>

Três jogos rodaram em VR, um deles mal foi testado: veja [jogos](docs/GAMES.pt-BR.md). Os outros são desconhecidos.

</details>

<details>
<summary><b>Pode estragar o jogo?</b></summary>
<br>

Os arquivos do jogo não são alterados. As bibliotecas são trocadas só na memória, pelo ShadowMount+, e o `uninstall` as
remove.

</details>

<details>
<summary><b>É seguro para o console?</b></summary>
<br>

É homebrew num console modificado: não há como prometer. Veja [segurança](SECURITY.pt-BR.md).

</details>

<details>
<summary><b>Precisa de internet?</b></summary>
<br>

Para jogar, não: tudo fica na sua rede. O PS5 pergunta ao GitHub de vez em quando se há versão nova, e só baixa quando
você manda.

</details>

<details>
<summary><b>Funciona no Meta Quest 3, 3S ou Pro?</b></summary>
<br>

Ninguém testou ainda. O app do headset usa OpenXR e declara suporte para Quest 2, 3, 3S e Pro, então eles podem
funcionar (o desenho dos controles pode sair errado). Só o Meta Quest 2 foi testado até agora;
[relatos](https://github.com/bps2414/othervisor/issues/new?template=report.md) ajudam muito.

</details>

<details>
<summary><b>Qual a diferença para o PS Remote Play ou Chiaki?</b></summary>
<br>

Remote Play e Chiaki transmitem apenas a tela plana 2D da TV. O Othervisor substitui as bibliotecas do PS VR2 (PSVR2)
em memória para que jogos de VR do PS5 rodem em VR estereoscópico real com 6DoF, codifica os dois olhos no próprio
console em H.264 ou H.265 e devolve cabeça, mãos e controles Sense pela rede, sem PC.

</details>

<details>
<summary><b>E headset de PC VR?</b></summary>
<br>

Não há suporte. O protocolo não depende do Quest, mas só existe o app do Quest.

</details>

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
