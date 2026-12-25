# Ajustes

[English](SETTINGS.md)

Mude os ajustes na página ou no painel. Eles ficam no console em `/data/othervisor/config.ini`, em linhas
`chave=valor`. Valem na próxima vez que um jogo abrir; os da tela do PS5 valem na hora.

Sem o `config.ini`, nada é transmitido, mas as bibliotecas falsas continuam dizendo aos jogos que há um headset.
Desinstale para ter os jogos exatamente como antes.

## Níveis de qualidade

| Nível | Imagem do jogo | Tela do PS5 | Observação |
|---|---|---|---|
| Economia | 1920×1080, 15 Mbit/s | menor | Wi-Fi fraco |
| Recomendado | 2560×1440, 30 Mbit/s | 1440p | o que o `install` grava |
| Máximo | 3840×2160, até 80 Mbit/s | 2160p | tira 32 MB a mais de memória do jogo; alguns jogos podem não abrir |

Os três usam H.265, 60 quadros por segundo, conversão na placa gráfica, foco no centro 40 e um
bitrate que baixa quando a rede piora.

## Chaves

| Chave | Valores (padrão) | O que faz |
|---|---|---|
| `video`, `head`, `controllers` | 0/1 | imagem no headset, rastreio da cabeça, controles do headset |
| `audio` | `tv`, `headset`, `both` | onde o som do jogo toca |
| `app` | 0/1 | só headsets permitidos; achados pelo app |
| `quality` | 0/1 | libera `codec`, `depth`, `view`, `hz`, `center`, `adaptive` e mais de 60 fps |
| `width`, `height` | 640–3840 × 360–2160 (2560×1440) | tamanho da imagem com os dois olhos |
| `fps` | 10–120 (60) | imagens enviadas por segundo; acima de 60 a imagem tem no máximo 2560×1440, e o jogo que não acompanha desce para 90 e depois para 60, até ser aberto de novo |
| `bitrate` | 1000–200000 kbit/s (30000) | |
| `codec` | `h264`, `h265` | |
| `depth` | 8, 10 (8) | bits por cor, só em H.265; 10 suaviza as faixas em áreas escuras e tira 80 MB do jogo |
| `view` | 0–2 (2) | 0 manda a imagem inteira do jogo; 1 deixa de fora o que o headset não mostra; 2 também avisa o jogo, que passa a desenhar menos: só o jogo visto pintando a imagem até os cantos, na próxima vez que abrir, porque os outros espremem uma máscara própria |
| `conversion` | `gpu`, `cpu` | quem converte a imagem para o codificador |
| `hz` | 0–120 (0) | ritmo que o jogo mira; 0 segue o `fps` |
| `center` | 0–60 | mais resolução no centro |
| `adaptive` | 0/1 | baixa o bitrate quando a rede piora |
| `extra_memory` | 0–256 MB (0) | pedida ao jogo para codificar em resolução maior; acima de 2560 de largura, 32; a um jogo que deixa pouca memória não se pede nada, e ele vai em 1440p, 8 bits |
| `headset` | `always`, `auto` | `auto` diz que não há headset se nenhum foi visto por 30 s, e os jogos híbridos abrem na TV |
| `headset_ip` | endereço | quando o broadcast não chega ao headset |
| `height_cm` | −100–200 (0) | sobe ou desce o chão; a aba Conforto do painel tem a dela, que soma com esta e muda na hora |
| `hand_angle` | −90–90 | inclinação das mãos; o painel tem a dele, como acima |
| `stick_dead` | 0–60 (15) | % do curso do analógico que o jogo não vê: aumente contra o drift |
| `hand_steady` | 0–100 (50) | suaviza a mão parada; 0 passa a mão como veio, com a previsão inteira |
| `hand_ahead` | 0–80 ms (40) | quanto à frente do agora as mãos aparecem |
| `prediction` | −1–100 (−1) | previsão de movimento em ms; −1 mede sozinho |
| `tv` | 0/1 (1) | imagem em tela cheia e sem distorção na TV durante o VR |
| `tv_info` | 0–2 (0) | informações desenhadas na TV |
| `tv_fps` | imagens por segundo (30) | com que frequência a TV é desenhada com um headset conectado |
| `screen` | 0/1 (1) | mostra a tela do PS5 no headset fora do VR |
| `screen_height` | 720–2160 (1440) | |
| `screen_bitrate` | 2000–100000 kbit/s (50000) | |
| `record` | 0/1 | grava 10 s de vídeo em `/data/othervisor` quando um jogo entra em VR |

Para quem desenvolve: `exact_pose`, `follow` (acompanhar a tela do headset), `prediction_order` (0–2), `own_gpu`, `gpu_lens`, `trace`, `photos`.

## Por jogo

Escolha um jogo em **Valem para** na página: só o que for diferente é guardado, em
`/data/othervisor/profiles/<título>.ini`. Os perfis só contam quando existe o `config.ini`.

## Ajustes do lado do headset

Tamanho e distância da tela, cenário, nitidez, desempenho, analógico e troca de botões ficam no app.
