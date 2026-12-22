# História

[English](HISTORY.md)

O projeto foi construído com o nome AnyVR e passou a se chamar Othervisor antes de ser publicado. Cresceu nesta
ordem, cada passo resolvendo o que travava o anterior.

1. **Fazer o jogo aceitar o VR.** Três bibliotecas com os nomes que um jogo espera de um PS VR2 (headset,
   rastreador e tela de preparação), respondendo que está tudo conectado e pronto.
2. **Ver a imagem.** O jogo entrega os dois olhos à biblioteca do headset; eles são convertidos, codificados
   pelo codificador de vídeo do PS5 e enviados por UDP. O codificador recusava a própria memória até receber um
   buffer que seria da reprojeção do PS VR2.
3. **Cabeça e mãos.** As posições do headset alimentam a biblioteca de rastreio; a previsão e a posição usada em
   cada imagem viajam junto, para o app redesenhar para onde a cabeça está agora.
4. **Um segundo motor.** Um jogo em Unity pedia as coisas de outro jeito (importações dentro dos próprios
   plugins, um olho por fatia de textura, controles conferidos em outros lugares).
5. **A tela do PS5.** Captura da tela inteira do console e um DualSense virtual, para o headset servir também
   fora do VR.
6. **Conforto.** Uma distorção "gelatinosa" veio de dados de correção de lente que mudavam depois de lidos; o
   trabalho passou para a placa gráfica. O tremor de subpixel do antisserrilhamento agora é retirado pelo app.
7. **Produto.** Página, painel no headset, pareamento, teste de conexão, instalador, três idiomas.

Os números medidos pelo caminho estão em [ARCHITECTURE.md](ARCHITECTURE.md) (em inglês).
