# Headsets e firmwares

[English](HEADSETS.md)

O Othervisor foi feito com um PS5 e um headset. O que acontece com os seus interessa, **também quando dá tudo certo**:
sem esses relatos ninguém sabe quais combinações funcionam.

## Testado até agora

| Headset | Situação |
|---|---|
| Meta Quest 2 | funciona; é o que foi usado para fazer o Othervisor |
| Meta Quest 3, 3S e Pro | ninguém testou ainda; o app diz que aceita, e pode mostrar os desenhos errados dos controles |
| Meta Quest (o primeiro) | ninguém testou ainda |
| Outros com Android e OpenXR, como o Pico | o app não foi adaptado: veja [outro headset](#outro-headset) |

| Firmware do console | Situação |
|---|---|
| 13.60 | funciona |
| Qualquer outro | ninguém testou ainda |

Os jogos estão em [GAMES.pt-BR.md](GAMES.pt-BR.md).

## Conte o que aconteceu

[Abra um relato](https://github.com/bps2414/othervisor/issues/new?template=report.md), em português ou inglês, com o
headset, o firmware, o jogo e o que você viu. "Funcionou, joguei 20 minutos" é um bom relato. Se algo deu errado, junte o
que o **Copiar relatório** da página do Othervisor dá logo depois de acontecer: ele deixa de fora endereços da rede e nomes
dos headsets, então escreva você o modelo.

O que mais ajuda agora:

- qualquer Quest que não seja o 2: conecta, as duas mãos e todos os botões funcionam, a imagem é nítida;
- qualquer firmware que não seja o 13.60: o jogo entra em VR, aparece imagem na TV;
- sessões de 30 minutos ou mais: calor, bateria, qualquer coisa que piorou;
- jogos que não estão na lista, mesmo que não abram.

## Outro headset

O lado do PS5 não sabe qual headset está ali: ele fala o [protocolo](PROTOCOL.md) (em inglês), por UDP. Há dois caminhos.

**Adaptar o app em `quest/`**, para um headset com Android e OpenXR. É C++ com OpenGL ES e o carregador da Khronos. O que
olhar:

| Onde | O quê |
|---|---|
| `quest/src/main.cpp`, perfis de interação | os botões só estão ligados aos controles Touch (`oculus/touch_controller`); acrescente o perfil dos outros controles, e a extensão dele se precisar |
| `quest/src/main.cpp`, extensões | três são obrigatórias: instância no Android, OpenGL ES e conversão de tempo. As de taxa da tela, nitidez, tela curva e desempenho só são usadas quando existem |
| `quest/src/draw.cpp` | os quadros extras precisam da `GL_QCOM_motion_estimation`, de chips Snapdragon |
| `quest/src/checkup.cpp` | o limite de dados por segundo do teste foi medido no decodificador de um Quest 2 |
| `quest/AndroidManifest.xml` | as categorias e os aparelhos aceitos da Meta; outros sistemas podem pedir os deles |
| `othervisor.py`, `quests()` | o instalador só aceita um Quest; até isso mudar, instale o app com `adb install` |

**Escrever outro cliente**, para um headset ligado a um PC, por exemplo. O [PROTOCOL.md](PROTOCOL.md) descreve os pacotes,
o [`protocol/stream_proto.h`](../protocol/stream_proto.h) é a referência, e o
[`tools/simulators/fake_headset.py`](../tools/simulators/fake_headset.py) é um cliente pequeno em Python que conecta e
recebe a imagem. O `fake_ps5.py`, ao lado, faz o papel do console, então dá para começar um cliente sem ter um.

Abra uma issue antes de uma mudança grande, para duas pessoas não fazerem a mesma coisa. As regras estão em
[CONTRIBUTING.pt-BR.md](../CONTRIBUTING.pt-BR.md).
