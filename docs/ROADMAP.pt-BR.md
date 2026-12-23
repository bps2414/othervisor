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

### A bancada: achar, corrigir e testar muito mais rápido

A maior parte do tempo de uma correção vai em abrir jogos num console de verdade, várias vezes, em ter um headset
acordado, e em alguém digitar endereços, olhar uma tela e contar o que apareceu. A ideia é achar e corrigir quase tudo no
PC em segundos, deixar um comando (ou um agente de código) fazer sozinho as rodadas nos aparelhos, e precisar de uma
pessoa só para o que tem que ser sentido dentro do headset.

É um só conjunto de ferramentas com duas portas: a linha de comando, que vem primeiro porque scripts e agentes a usam, e um
app de PC por cima do mesmo código, para pessoas. Nada é feito duas vezes. O que hoje está em `tools/` passa a fazer
parte dele.

Na ordem que economiza mais tempo:

**1. Aparelhos achados sozinhos**

- Achar o PS5 e o headset na rede, sem digitar endereço. O headset já se anuncia; o serviço do PS5 responderia do mesmo
  jeito.
- Lembrar cada aparelho pela identidade e não pelo endereço, para um endereço novo do roteador não mudar nada. Vários
  consoles e headsets, cada um com um nome. O endereço à mão continua possível, para redes que bloqueiam a busca.
- Por cabo também: o headset por USB, e o PS5 por cabo de rede direto no PC. O melhor caminho que funcionar é
  escolhido, e a ferramenta diz qual é.
- Um comando `status`: o que está ligado, por qual caminho, versão de cada parte, jogo aberto, bateria, temperatura, espaço
  livre e o que falta para começar. Avisa cedo quando algo está desligado, dormindo, com pouca bateria ou desatualizado.
- Toda ferramenta que hoje pede `--host` deixa de precisar dele.

**2. Uma só linha de comando**

- Um comando `othervisor` para tudo: `status`, `build`, `install`, `open`, `close`, `press`, `photo`, `record`, `logs`,
  `test`, `round`, `compare`.
- Respostas para pessoas por padrão e em JSON quando pedido, códigos de saída claros e limite de tempo em toda espera,
  para um agente usar sem ninguém olhando.
- `round`: compilar, instalar, abrir cada jogo, entrar em VR, guardar o registro, uma foto da TV e do headset e os quadros por
  segundo, fechar, e comparar com a rodada anterior. Termina com um veredito curto: o que melhorou, piorou ou quebrou.
- `watch`: salvar um arquivo, e só a parte que mudou é compilada, enviada e reiniciada.
- Compilar e enviar só o que mudou, e voltar à última versão que funcionou com um comando.

**3. Um ambiente de PC, sem aparelho nenhum**

- Gravar o que um jogo pede às bibliotecas falsas (chamadas, tamanhos, ordem e tempos, nada do jogo em si) e repetir isso
  no PC. Um problema visto uma vez no console poderia ser repetido em segundos. As gravações ficam fora do repositório.
- O app do headset numa janela do PC, com mouse, teclado ou um controle comum no lugar da cabeça e das mãos, para mexer no
  painel, na sobreposição e no vídeo sem headset.
- O caminho inteiro num PC só: PS5 falso, serviço e app do headset juntos, abertos por um comando.
- Rede ruim sob demanda: perda, atraso, variação e quedas, com casos prontos (Wi-Fi fraco, roteador ocupado, cabo puxado).
- Outros headsets como perfis (tamanho e taxa da tela, campo de visão, controles), para pegar o que só funciona no Quest 2.
- Movimento de cabeça e mãos gravado e repetido sempre igual, para comparar duas versões de forma justa.

**4. O app de PC**

- A tela do PS5, a visão do headset e o que o jogo desenhou, ao vivo e lado a lado.
- Controlar os dois pelo PC: o controle virtual no PS5; botões, apontar e cabeça no headset. Gravar uma sequência e
  repetir como teste.
- Gráficos ao vivo de quadros, atraso, rede, bateria e temperatura, e os registros de todas as partes num relógio só, com
  busca e filtros. Clicar num pico do gráfico leva àquele momento nos registros.
- Ajustes mudados ao vivo, com dois conjuntos lado a lado (A/B) e um botão para voltar.
- Instalar, atualizar, abrir e fechar jogos, e restaurar, com um botão.
- Começa como uma página local, igual à janela do instalador, aberta só no próprio PC. Vira um app separado só se a página
  não der conta do vídeo ou dos controles.

**5. Problemas que se explicam**

- Um arquivo por problema: registros, ajustes, versões, fotos e os últimos segundos de números, com endereços, nomes e
  dados de conta removidos antes de salvar.
- Falhas conhecidas reconhecidas nos registros, com a causa provável e o que tentar.
- Quando uma rodada falha, achar qual mudança quebrou, testando as versões do meio.
- Imagem preta, travada, rasgada ou num olho só notada pela ferramenta, sem ninguém olhando.
- Travamentos com o nome da função e a linha, em vez de um endereço.

**6. Testes que não fazem ninguém esperar**

- Rodar só os testes do que mudou durante o trabalho, lado a lado, e dividir os mais lentos. Todos continuam rodando antes
  de uma versão.
- Um histórico de cada jogo e versão (quadros, atraso, temperatura, tempo de abertura), com aviso quando um número piora.
- Rodadas longas deixadas sozinhas: 30 minutos ou mais, suspender e retomar, quedas de rede, abrir e fechar muitas vezes.
- Um console e um headset deixados ligados como estação de teste, usados um por vez, para duas rodadas nunca se chocarem.

Limites mantidos de propósito: toda espera termina, uma rodada nunca deixa o console sem caminho de volta, o headset volta a
poder dormir no fim, nada sai da rede local, e o PC nunca instala nem controla um aparelho que o dono não aceitou uma vez.
A sensação da imagem em movimento, o conforto e o som continuam precisando de uma pessoa.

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
