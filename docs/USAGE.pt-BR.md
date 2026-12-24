# Como usar o Othervisor

[English](USAGE.md)

## Toda vez

1. Ligue o PS5 e inicie o homebrew como de costume. O serviço sobe sozinho.
2. Abra o **Othervisor** no headset. Ele mostra a tela do PS5.
3. Abra um jogo de PS VR2. Quando ele entra em VR, a imagem passa a ser a do jogo.

## Controles

Os controles do headset agem como controles Sense do PS VR2 em VR e como um DualSense na tela do PS5.

| No Quest | No PS5 |
|---|---|
| A / B | X / Círculo |
| X / Y | Quadrado / Triângulo |
| Gatilhos | L2 / R2 |
| Botões laterais (grip) | L1 / R1 |
| Clique do analógico | L3 / R3 |
| Menu (☰), tocado ou segurado | Options |
| ☰ + gatilho esquerdo | Create |
| ☰ + B | PS (do VR, vai para a tela do PS5) |
| ☰ + analógico direito | Direcional (só na tela do PS5) |
| ☰ + A | Clique do touchpad (só na tela do PS5) |
| Clicar os dois analógicos com os dois gatilhos puxados | Painel do Othervisor |
| Botão Meta segurado | Recentralizar o headset (como em qualquer app do Quest) |

Segurar **Options** também pede ao jogo que recentralize, nos jogos que têm isso. Com os dois gatilhos
puxados, o clique do analógico espera uma fração de segundo, para separar o atalho do painel de um clique do
jogo.

No painel dá para transformar o analógico esquerdo em direcional e trocar A com B, gatilho com grip ou os dois
analógicos.

## O painel

- **PS5**: controles do console e, com um jogo em VR, a troca entre o jogo e a tela do PS5.
- **Tela**: tamanho, distância, curvatura, cenário e moldura do telão. Vale também para jogos que desenham fora
  do VR.
- **Imagem**: nível de qualidade, taxa da tela, nitidez, desempenho do headset, o que a TV mostra durante o VR e o
  que você vê enquanto o jogo carrega: uma poeira de luz (com um som suave só na primeira vez que o jogo entra em VR), sem som ou
  tudo preto.
- **Conexão**: estado da rede e o teste que confere o Wi-Fi, o console e a rede e escolhe a qualidade. A versão e as
  atualizações também ficam aqui: veja [INSTALL.pt-BR.md](INSTALL.pt-BR.md#atualizar).
- **Números**: como o jogo está indo, por cima dele, no canto que você escolher ou embaixo, no meio. **Simples** mostra quadros por segundo,
  atraso e bateria; **Tudo** junta a tela, a rede e a temperatura. **Marcar** é para quando algo estranho acontecer: os
  registros do PS5 e do headset guardam os últimos 30 segundos de números, e o PS5 guarda uma foto do jogo.

## A página

`http://ENDERECO_DO_PS5:9780`, ou o atalho na aba Mídia do PS5. Mostra o que está rodando, atraso, quadros e
perdas, aceita ou esquece headsets, muda todos os ajustes (para todos os jogos ou só um; o que você não
precisa para jogar fica em **Avançado**), copia um relatório para pedir ajuda e mostra os logs. Não tem senha: veja [SECURITY.pt-BR.md](../SECURITY.pt-BR.md).

## Conforto e atraso

A imagem viaja pela rede, então há mais atraso do que com um headset ligado por cabo ao console. O app
redesenha cada imagem para onde a sua cabeça está agora, o que esconde a maior parte disso quando você olha em
volta; as mãos e os acontecimentos do jogo ainda chegam atrasados. Pare se passar mal.
