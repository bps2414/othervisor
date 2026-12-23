# Próximos passos e limites conhecidos

[English](ROADMAP.md)

Não há datas prometidas.

## A seguir

- Números dentro do headset. Hoje eles só aparecem na TV. Uma sobreposição por cima do jogo, desligada por padrão e
  ligada no painel, para notar algo estranho sem tirar o headset nem ler registros:
  - quadros por segundo que o jogo desenha, e a taxa da tela do headset (60 para 120, por exemplo);
  - se quadros extras estão sendo criados, e quantas imagens foram repetidas ou atrasaram;
  - atraso do movimento até a imagem, e o tempo de ida e volta da rede;
  - dados por segundo, e pacotes perdidos;
  - bateria e temperatura do headset.
- Um botão no painel para marcar um momento. Quando algo estranho acontecer, é só apertar e continuar jogando: o registro
  guarda os segundos antes de o painel ser aberto, com todos os números acima, para achar depois.

Os dois ficam no painel, sem combinação nova nos controles: eles têm poucos botões e o jogo precisa deles.

### Ferramentas, para as correções saírem mais rápido

A maior parte do tempo de uma correção vai em abrir jogos num console de verdade, várias vezes, e em ter um headset
acordado. A ideia é achar e corrigir quase tudo no PC e usar os aparelhos só na conferência final.

- Gravar o que um jogo pede às bibliotecas falsas (chamadas, tamanhos, ordem e tempos, nada do jogo em si) e repetir isso
  no PC. Um problema visto uma vez no console poderia ser repetido em segundos. As gravações ficam fora do repositório.
- O app do headset numa janela do PC, para mexer no painel, na sobreposição e no vídeo sem headset.
- Um só comando para uma rodada no console: compilar, instalar, abrir cada jogo, entrar em VR, guardar o registro, uma foto
  da TV e os quadros por segundo, e comparar com a rodada anterior.
- Achar o PS5 e o headset sozinho, em vez de pelo endereço, e avisar cedo quando um está desligado ou com pouca bateria.
- Rodar só os testes do que mudou durante o trabalho, e dividir os mais lentos. Todos continuam rodando antes de uma versão.

## Antes da 1.0

- Rodar a versão renomeada num console e num headset: instalar, os três jogos, a tela do PS5, o painel, o teste
  que configura, desinstalar e a migração da instalação antiga (AnyVR).

## Não conferido em aparelho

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
