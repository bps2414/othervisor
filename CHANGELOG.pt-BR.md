# Mudanças

[English](CHANGELOG.md)

O que mudou para quem joga, da mais nova para a mais antiga. Começa na 0.3.2; as versões anteriores estão descritas nas
[releases](https://github.com/bps2414/othervisor/releases) (em inglês).

## 0.3.6 (24/12/2026)

Só o PS5 mudou: o app do headset continua na 0.3.5.

### Corrigido

- **O som do Resident Evil Village chega ao headset.** Ele saía só na TV.
- **Legendas, tutoriais e avisos aparecem também na TV**, um pouco menores que no headset, para caberem.

## 0.3.5 (23/12/2026)

Atualize primeiro o PS5, depois o app do headset.

### Novo

- **Luz no lugar do preto enquanto o jogo carrega.** Na primeira vez que um jogo entra em VR, uma corrente de poeira de luz se
  abre em volta de você e forma o sol do Othervisor, com um som suave, até o jogo ter imagem. Os carregamentos no meio do jogo
  ganham só alguns grãos calmos, sem som. Nunca atrasa o jogo, e a aba Imagem do painel tem **Ao carregar** para deixar sem som ou
  tudo preto.
- O PS5 responde a um computador da mesma rede que procura por ele, então o instalador o acha na hora. Na linha de comando,
  `remember` guarda o seu PS5 e o seu headset, e não precisa mais do `--host`.

## 0.3.4 (23/12/2026)

Atualize primeiro o PS5, depois o app do headset.

### Novo

- **Números sobre o jogo**, desligados até você ligar na nova aba Números do painel: uma lista simples ou tudo, no canto que
  você escolher.
- **Marcar**, na mesma aba, para quando algo estranho acontecer: o registro guarda os últimos 30 segundos de números e uma
  foto do jogo.

### Corrigido

- Legendas, tutoriais e avisos não apareciam nos jogos que os desenham separados da imagem, como o Horizon Call of the
  Mountain, que parecia travado enquanto esperava um botão.
- O headset saía do jogo e voltava quando ele parava alguns segundos para carregar. Agora a última imagem fica, com uma linha
  dizendo que está carregando.

## 0.3.3 (23/12/2026)

Só o PS5 mudou: o app do headset continua na 0.3.2.

### Novo

- Imagem na TV para jogos que não mostram nada nela durante o VR, como o Horizon Call of the Mountain.

### Corrigido

- O Horizon Call of the Mountain mostrava o mundo por um ovo estreito. Agora todo jogo começa com o campo de visão inteiro
  de um PS VR2, e só ao jogo visto pintando a imagem toda se pede menos, o que o deixa mais nítido.
- Jogos que esperam pela tela perdiam tempo a cada imagem: o Horizon desenhava umas 53 por segundo em vez de 60.

## 0.3.2 (23/12/2026)

Atualize primeiro o PS5, depois o app do headset.

### Novo

- **Copiar relatório**, na página: o que um pedido de ajuda precisa, sem endereços da rede nem nomes dos headsets.
- O headset avisa que o jogo está carregando enquanto a imagem está preta, e o que fazer se demorar demais.
- A página e o headset dizem em uma linha se o problema vem da rede ou do jogo.
- No headset, a aba Imagem explica a opção para a qual você aponta.
- O registro diz o nome de cada função que um jogo pediu e que só tem uma resposta padrão.

### Mudou

- A página mostra só o que você precisa para jogar; o resto fica em **Avançado**, em grupos.
- Textos mais claros em inglês, português e espanhol.
- Todos os níveis de qualidade baixam o bitrate quando a rede piora, não só o Máximo.

### Corrigido

- O controle parava de funcionar depois de trocar o perfil do PS5.
- As funções que uma cópia do jogo pula são postas de volta, não importa o que a cópia escreveu por cima. Era o que
  impedia o tiro no Resident Evil Village, o único jogo de verdade com o problema que foi testado.
- Os plugins de um jogo são achados em qualquer pasta, e os grandes também são lidos.
- Os pacotes de vídeo saem mais espaçados enquanto a rede perde pacotes.
- O vídeo podia ficar lento quando outro programa ocupava o codificador na hora de abrir o jogo. Só testado no computador.
