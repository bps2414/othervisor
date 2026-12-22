# Segurança

[English](SECURITY.md)

O Othervisor foi feito para a **sua rede de casa**.

- A página do console (porta 9780) **não tem senha**. Qualquer um na mesma rede pode mudar ajustes, permitir um
  headset e ler os logs. Ela recusa pedidos feitos por um nome que não seja um endereço IP ou `localhost`, e as
  mudanças precisam de um cabeçalho próprio, para que uma página da internet não a use pelo seu navegador.
- A transmissão entre console e headset **não é criptografada**. Alguém na rede pode assistir e pode tentar
  mandar comandos.
- A lista de headsets permitidos evita acidentes, não um invasor na sua rede.
- Ele roda num console modificado, dentro dos jogos, com os poderes que isso traz. Não há garantia de que não
  vá derrubar um jogo ou o console.

Não exponha essas portas à internet e não use em redes públicas ou compartilhadas.

## Avisar de um problema

Use o relato privado de vulnerabilidade do GitHub (aba **Security** do repositório). Se ele não estiver
disponível, abra uma issue dizendo apenas que tem um problema de segurança para contar, sem os detalhes.
