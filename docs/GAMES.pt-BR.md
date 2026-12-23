# Jogos

[English](GAMES.md)

Testados num PS5 (firmware 13.60) com um Quest 2. Os três abrem, entram em VR e mandam a imagem com a 0.3.2.
"Simulado" quer dizer um programa no PC no lugar do headset.

| Jogo | Estilo | Visto | Não visto ou ainda ruim |
|---|---|---|---|
| Resident Evil Village (modo VR) | olhos lado a lado, híbrido | entra em VR pelo próprio menu, 60 imagens por segundo; cabeça e mãos; o tiro, confirmado por uma pessoa na 0.3.1; imagem cheia na TV | sessões longas; o texto dos menus não é muito nítido |
| Horizon Call of the Mountain | olhos lado a lado | preto por uns 45 segundos enquanto carrega, depois a cena de calibração com as duas mãos, de 52 a 54 imagens por segundo e nada perdido, num Quest 2; 1440p e 8 bits porque deixa pouca memória | tudo depois da calibração; som; sem imagem na TV durante o VR |
| Beat Saber | Unity, um olho por fatia | VR e sabres rastreados; pedindo 120, de 91 a 120 imagens por segundo nas primeiras telas | uma música inteira, vibração; sem imagem na TV durante o VR; uma abertura, simulada, ficou preta e abrir de novo resolveu |

Outros jogos de PS VR2 são desconhecidos. Um jogo pode pedir algo que as bibliotecas falsas ainda não
respondem, e aí pode se recusar a entrar em VR ou não mostrar nada. O registro diz o nome de cada função que ninguém
respondeu ainda (`UNANSWERED`), que é o que mais ajuda num relato.

O que se aprendeu com esses três não está preso a eles: funções que uma cópia do jogo pula são postas de volta, os
plugins são achados em qualquer pasta, e a memória é pedida conforme o que o jogo deixa.

## Relatar um jogo

Jogue até acontecer, abra a página do Othervisor num celular ou computador e escolha **Copiar relatório**. Cole numa
issue com o jogo, o firmware do console, o headset e o que você viu. Endereços da rede e nomes dos headsets ficam de fora.
Não anexe arquivos de jogo, executáveis ou dumps de memória.

## Ajuste por jogo

Ajustes que só um jogo precisa vão no perfil dele (veja [SETTINGS.pt-BR.md](SETTINGS.pt-BR.md)). O código em si
não conhece jogo nenhum.
