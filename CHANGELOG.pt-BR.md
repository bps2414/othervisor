# Mudanças

[English](CHANGELOG.md)

O que mudou para quem joga, da mais nova para a mais antiga. Começa na 0.3.2; as versões anteriores estão descritas nas
[releases](https://github.com/bps2414/othervisor/releases) (em inglês).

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
