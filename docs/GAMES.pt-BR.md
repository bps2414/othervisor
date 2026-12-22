# Jogos

[English](GAMES.md)

Testados num PS5 (firmware 13.60) com um Quest 2, usando a versão de antes da mudança de nome para Othervisor.

| Jogo | Estilo | Visto | Não visto ou ainda ruim |
|---|---|---|---|
| Resident Evil Village (modo VR) | olhos lado a lado, híbrido | menus e jogo em VR a cerca de 59 imagens por segundo e uns 70 ms; cabeça e mãos; imagem cheia na TV | nitidez dos menus; sessões longas |
| Beat Saber | Unity, um olho por fatia | VR, sabres rastreados, cerca de 59 imagens por segundo e uns 70 ms nas primeiras telas; música inteira e vibração não conferidas | sem imagem na TV durante o VR; picos de atraso. A partir da 0.3.0 a placa gráfica faz a conversão (2,8 ms em vez de uns 10) e, pedindo 120, ele desenhou de 91 a 119 imagens por segundo na primeira tela, visto com um headset simulado |

Outros jogos de PS VR2 são desconhecidos. Um jogo pode pedir algo que as bibliotecas falsas ainda não
respondem, e aí pode se recusar a entrar em VR ou não mostrar nada.

## Relatar um jogo

Abra uma issue com o jogo, o firmware do console, o headset, o que você viu e os logs (`othervisor.py log`).
Não anexe arquivos de jogo, executáveis ou dumps de memória.

## Ajuste por jogo

Ajustes que só um jogo precisa vão no perfil dele (veja [SETTINGS.pt-BR.md](SETTINGS.pt-BR.md)). O código em si
não conhece jogo nenhum.
