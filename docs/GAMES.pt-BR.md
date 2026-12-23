# Jogos

[English](GAMES.md)

Testados num PS5 (firmware 13.60) com um Quest 2. Os três abrem, entram em VR e mandam a imagem com a 0.3.4.
"Simulado" quer dizer um programa no PC no lugar do headset.

| Jogo | Estilo | Visto | Não visto ou ainda ruim |
|---|---|---|---|
| Resident Evil Village (modo VR) | olhos lado a lado, híbrido | uma pessoa jogou o tutorial de VR inteiro na 0.3.2: cabeça, mãos e tiro; 60 imagens por segundo; imagem cheia na TV | sessões mais longas que isso; o texto dos menus não é muito nítido |
| Horizon Call of the Mountain | olhos lado a lado | preto por uns 45 segundos enquanto carrega, depois dá para jogar: uma pessoa jogou na 0.3.3, com o campo de visão inteiro e a imagem na TV; as legendas e avisos vêm numa camada própria, mostrada a partir da 0.3.4; 1440p e 8 bits porque deixa pouca memória | sessões longas |
| Beat Saber | Unity, um olho por fatia | VR e sabres rastreados; uma pessoa começou uma música; pedindo 120, de 91 a 120 imagens por segundo nas primeiras telas; o próprio jogo desenha a imagem dele na TV | uma música inteira, vibração; uma abertura, simulada, ficou preta e abrir de novo resolveu |

Outros jogos de PS VR2 são desconhecidos. Um jogo pode pedir algo que as bibliotecas falsas ainda não
respondem, e aí pode se recusar a entrar em VR ou não mostrar nada. O registro diz o nome de cada função que ninguém
respondeu ainda (`UNANSWERED`), que é o que mais ajuda num relato.

O que se aprendeu com esses três não está preso a eles: funções que uma cópia do jogo pula são postas de volta, os
plugins são achados em qualquer pasta, a memória é pedida conforme o que o jogo deixa, a TV recebe uma imagem quando o
jogo não mostra nada nela, e só ao jogo visto pintando a imagem inteira se pede o campo mais estreito do headset.

## Relatar um jogo

Relatos de jogos que funcionaram também contam. Jogue até acontecer, abra a página do Othervisor num celular ou computador e escolha **Copiar relatório**. Cole numa
issue com o jogo, o firmware do console, o headset e o que você viu. Endereços da rede e nomes dos headsets ficam de fora.
Não anexe arquivos de jogo, executáveis ou dumps de memória.

## Ajuste por jogo

Ajustes que só um jogo precisa vão no perfil dele (veja [SETTINGS.pt-BR.md](SETTINGS.pt-BR.md)). O código em si
não conhece jogo nenhum.
