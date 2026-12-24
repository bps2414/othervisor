# Próximos passos e limites conhecidos

[English](ROADMAP.md)

Não há datas prometidas.

## A seguir

### A bancada: o que falta

As ferramentas que acham os aparelhos, compilam, enviam, jogam rodadas, comparam, explicam falhas e rodam o app do headset no
PC estão em [tools/WORKBENCH.md](tools/WORKBENCH.md) (em inglês). Ainda em aberto:

- Rodar tudo num console e num headset: até aqui, as rodadas só foram jogadas contra um console inventado.
- Na página: o que o jogo desenhou ao lado das duas telas, bateria e temperatura nos gráficos, o registro do headset no mesmo
  relógio que o do jogo, apontar na imagem ao vivo do headset, e ajustes mudados durante o jogo com um botão para voltar.
- Os números do Quest 3, 3S e Pro tirados dos próprios headsets.

Limites mantidos de propósito: toda espera termina, uma rodada nunca deixa o console sem caminho de volta, o headset volta a
poder dormir no fim, nada sai da rede local, e o PC nunca instala nem controla um aparelho que o dono não aceitou uma vez.
A sensação da imagem em movimento, o conforto e o som continuam precisando de uma pessoa.

## Antes da 1.0

- Rodar a versão renomeada num console e num headset: instalar, os três jogos, a tela do PS5, o painel, o teste
  que configura, desinstalar e a migração da instalação antiga (AnyVR).

## Não conferido em aparelho

- A bancada: o PS5 respondendo à busca, `send`, `round`, `soak`, `bisect`, a gravação das chamadas de um jogo e as telas ao
  vivo da página.
- Os números sobre o jogo, o botão Marcar e a última imagem que fica enquanto o jogo carrega, dentro de um headset: o desenho
  foi visto num PC, e o lado do console foi testado com o headset simulado.
- A poeira de luz enquanto o jogo carrega, dentro de um headset: só foi vista no app rodando no PC, com um PS5 falso que carrega no
  escuro. Falta ver o conforto, o tamanho do sol, quanto ela pede de um Quest 2, o som junto com o de um jogo e se um jogo de
  verdade, fechado e aberto de novo, ganha a sua abertura.
- Legendas e tutoriais do Horizon durante o jogo: o que se viu voltar foi um aviso do menu.
- As camadas do Resident Evil Village com algo dentro, e o lugar dos painéis planos dele.
- Como os quadros extras ficam em movimento, e os passos contra o calor.
- O Horizon Call of the Mountain por mais tempo que o começo dele.
- A imagem na TV em outro firmware, quando o jogo abriu a TV antes de nós.
- O vídeo mais espaçado num Wi-Fi que perde pacotes de verdade: foi medido com um simulado.
- Beat Saber com uma música inteira, som e vibração.
- Uma sessão de 30 minutos ou mais, e o aquecimento do headset.
- Queda de rede no meio de um jogo (só testada no PC; uma vez, trocar o cabo do console o travou).
- Jogo suspenso e retomado.
- A gravação automática de clipes do console ligada ao mesmo tempo.
- Conexão por cabo USB.
- Quest 3, 3S e Pro (inclusive os desenhos dos controles).

## Limites conhecidos

- Legendas e avisos que o jogo desenha numa camada própria não aparecem na TV, nem quando é o processador, e não o chip
  gráfico, que converte o vídeo.
- Um só firmware testado (13.60) e um só headset (Quest 2).
- Beat Saber: em 120 ele desenha de 91 a 120 imagens por segundo. Uma abertura ficou
  preta até o jogo ser aberto de novo, e o motivo não é conhecido.
- O Horizon Call of the Mountain fica preto por uns 45 segundos enquanto carrega; o app avisa.
- O Resident Evil Village desenha no máximo umas 70 imagens por segundo: 60 é o ritmo firme dele.
- O texto dos menus do Resident Evil Village não é muito nítido.
- Uma só sessão do codificador de vídeo: recursos de gravação que precisam dele podem não funcionar junto.
- A página não tem senha e a transmissão não é criptografada (veja [SECURITY.pt-BR.md](../SECURITY.pt-BR.md)).

## Ideias

- Mais jogos, com perfis.
- Outros headsets (o protocolo não depende do Quest).
